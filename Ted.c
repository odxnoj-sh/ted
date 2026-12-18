#define _XOPEN_SOURCE 700
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#endif
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

static char *text;
static size_t tlen;
static size_t tcap;
static size_t cur;
static char *cut;
static size_t cutlen;
static size_t cutcap;
static char *path;
static struct termios saved;
static int raw_on;
static int dirty;
static int pushback = -1;
static size_t twidth = 80;
static size_t theight = 24;
static size_t trows = 23;
static size_t gutter;
static size_t gdigits;
static size_t cwidth = 80;
static size_t anchor;
static size_t vrow;
static size_t srow;
static char *lastfind;
static volatile sig_atomic_t winched;
static volatile sig_atomic_t tstp_req;
static char *obuf;
static size_t olen;
static size_t ocap;
static char **crow;
static size_t *clen;
static unsigned char *ckind;
static size_t crows;
static int cvalid;
static char *rbuf;
static size_t rlen;
static size_t rcap;

typedef struct {
    size_t pos;
    size_t ins;
    size_t del;
    char *data;
} Hist;

static Hist *hist;
static size_t hist_n;
static size_t hist_cap;
static size_t hist_at;

enum { K_NONE = 256, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_DEL, K_HOME, K_END, K_PGUP, K_PGDN, K_ESC, K_EOF, K_RESIZE, K_SUSPEND };

static size_t lineno(size_t p);

static void rawout(const char *s, size_t n) {
    while (n) {
        ssize_t r = write(STDOUT_FILENO, s, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (r == 0) return;
        s += (size_t)r;
        n -= (size_t)r;
    }
}

static void flushout(void) {
    if (olen) {
        rawout(obuf, olen);
        olen = 0;
    }
}

static void wr(const char *s, size_t n) {
    if (!n) return;
    if (n > SIZE_MAX - olen) {
        flushout();
        rawout(s, n);
        return;
    }
    if (olen + n > ocap) {
        size_t want = olen + n;
        size_t nc = ocap ? ocap : 4096;
        char *p;
        while (nc < want) {
            if (nc > SIZE_MAX / 2) {
                nc = want;
                break;
            }
            nc *= 2;
        }
        p = obuf ? realloc(obuf, nc) : malloc(nc);
        if (!p) {
            flushout();
            rawout(s, n);
            return;
        }
        obuf = p;
        ocap = nc;
    }
    memcpy(obuf + olen, s, n);
    olen += n;
}

static void ws(const char *s) {
    wr(s, strlen(s));
}

static void mv(size_t n, char c) {
    char b[32];
    int k;
    if (!n) return;
    k = snprintf(b, sizeof b, "\x1b[%zu%c", n, c);
    if (k > 0) wr(b, (size_t)k);
}

static void restore(void) {
    if (raw_on) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
        raw_on = 0;
    }
}

static void onsig(int sig) {
    (void)sig;
    restore();
    write(STDOUT_FILENO, "\n", 1);
    _exit(1);
}

#ifdef SIGWINCH
static void onwinch(int sig) {
    (void)sig;
    winched = 1;
}
#endif

#ifdef SIGTSTP
static void ontstp(int sig) {
    (void)sig;
    tstp_req = 1;
}
#endif

static void catchsig(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onsig;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGQUIT, &sa, NULL);
#ifdef SIGWINCH
    sa.sa_handler = onwinch;
    sigaction(SIGWINCH, &sa, NULL);
#endif
#ifdef SIGTSTP
    sa.sa_handler = ontstp;
    sigaction(SIGTSTP, &sa, NULL);
#endif
}

static void setraw(void) {
    struct termios t;
    if (tcgetattr(STDIN_FILENO, &saved) < 0) return;
    t = saved;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
    t.c_iflag &= ~(tcflag_t)(IXON | ICRNL);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSADRAIN, &t) < 0) return;
    raw_on = 1;
}

static void getsize(void) {
    struct winsize w;
    size_t rows = 24, cols = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0) {
        if (w.ws_row > 0) rows = w.ws_row;
        if (w.ws_col > 0) cols = w.ws_col;
    } else if (ioctl(STDIN_FILENO, TIOCGWINSZ, &w) == 0) {
        if (w.ws_row > 0) rows = w.ws_row;
        if (w.ws_col > 0) cols = w.ws_col;
    }
    if (rows < 2) rows = 2;
    if (cols < 1) cols = 1;
    theight = rows;
    trows = rows - 1;
    twidth = cols;
}

static void setlayout(void) {
    size_t n = lineno(tlen);
    size_t d = 1, g;
    while (n >= 10) {
        n /= 10;
        d++;
    }
    g = d + 1;
    if (g + 1 > twidth) {
        gutter = 0;
        gdigits = 0;
        cwidth = twidth;
        return;
    }
    gutter = g;
    gdigits = d;
    cwidth = twidth - g;
}

static void oom(void) {
    restore();
    flushout();
    rawout("out of memory\n", 14);
    exit(1);
}

static void reserve(size_t n) {
    size_t want;
    size_t nc;
    char *p;
    if (n > SIZE_MAX - tlen) oom();
    want = tlen + n;
    if (want <= tcap) return;
    nc = tcap ? tcap : 256;
    while (nc < want) {
        if (nc > SIZE_MAX / 2) {
            nc = want;
            break;
        }
        nc *= 2;
    }
    p = text ? realloc(text, nc) : malloc(nc);
    if (!p) oom();
    text = p;
    tcap = nc;
}

static void put(size_t p, const char *s, size_t n) {
    if (!n) return;
    reserve(n);
    memmove(text + p + n, text + p, tlen - p);
    memcpy(text + p, s, n);
    tlen += n;
    if (p <= cur) cur += n;
    dirty = 1;
}

static void zap(size_t p, size_t n) {
    if (!n || p >= tlen) return;
    if (n > tlen - p) n = tlen - p;
    memmove(text + p, text + p + n, tlen - p - n);
    tlen -= n;
    if (cur > p) cur = cur >= p + n ? cur - n : p;
    dirty = 1;
}

static void setcut(const char *s, size_t n) {
    char *p;
    if (n > cutcap) {
        size_t nc = cutcap ? cutcap : 64;
        while (nc < n) {
            if (nc > SIZE_MAX / 2) {
                nc = n;
                break;
            }
            nc *= 2;
        }
        p = cut ? realloc(cut, nc) : malloc(nc);
        if (!p) oom();
        cut = p;
        cutcap = nc;
    }
    if (n) memcpy(cut, s, n);
    cutlen = n;
}

static void hist_add(size_t pos, size_t ins, size_t del, const char *data) {
    size_t n = ins ? ins : del;
    char *d = NULL;
    if (n) {
        d = malloc(n);
        if (!d) oom();
        memcpy(d, data, n);
    }
    while (hist_n > hist_at) {
        hist_n--;
        free(hist[hist_n].data);
    }
    if (hist_n == hist_cap) {
        if (hist_cap >= 512) {
            free(hist[0].data);
            memmove(hist, hist + 1, (hist_n - 1) * sizeof *hist);
            hist_n--;
        } else {
            size_t nc = hist_cap ? hist_cap * 2 : 64;
            Hist *p = realloc(hist, nc * sizeof *hist);
            if (!p) oom();
            hist = p;
            hist_cap = nc;
        }
    }
    hist[hist_n].pos = pos;
    hist[hist_n].ins = ins;
    hist[hist_n].del = del;
    hist[hist_n].data = d;
    hist_n++;
    hist_at = hist_n;
}

static size_t bol(size_t p) {
    while (p && text[p - 1] != '\n') p--;
    return p;
}

static size_t eol(size_t p) {
    while (p < tlen && text[p] != '\n') p++;
    return p;
}

static size_t u8len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 0;
}

static int u8width(const char *s, size_t n) {
    size_t l = u8len((unsigned char)s[0]);
    unsigned int cp;
    size_t i;
    int w;
    if (l < 2 || l > n) return 1;
    cp = (unsigned char)s[0] & (0xFF >> (l + 1));
    for (i = 1; i < l; i++) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) return 1;
        cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
    }
    w = wcwidth((wchar_t)cp);
    return w < 0 ? 1 : w;
}

static void scan(const char *s, size_t n, size_t *row, size_t *col) {
    size_t r = *row;
    size_t c = *col;
    size_t i = 0;
    while (i < n) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '\n') {
            r++;
            c = 0;
            i++;
        } else if (ch == '\t') {
            size_t t = (c + 8) & ~(size_t)7;
            if (t >= cwidth) {
                r++;
                t = 0;
            }
            c = t;
            i++;
        } else if (ch < 0x20 || ch == 0x7f) {
            i++;
        } else {
            size_t l = u8len(ch);
            int w;
            if (l == 0 || l > n - i) l = 1;
            w = u8width(s + i, l);
            if ((size_t)w > cwidth) w = (int)cwidth;
            if (c + (size_t)w > cwidth) {
                r++;
                c = 0;
            }
            c += (size_t)w;
            i += l;
        }
    }
    *row = r;
    *col = c;
}

static void vpos(size_t p, size_t *row, size_t *col) {
    *row = 0;
    *col = 0;
    scan(text, p, row, col);
}

static size_t rowat(size_t p) {
    size_t r, c;
    vpos(p, &r, &c);
    return r;
}

static size_t nextrow(size_t p) {
    size_t col = 0;
    while (p < tlen) {
        unsigned char ch = (unsigned char)text[p];
        if (ch == '\n') return p + 1;
        if (ch == '\t') {
            size_t t = (col + 8) & ~(size_t)7;
            if (t >= cwidth) return p + 1;
            col = t;
            p++;
        } else if (ch < 0x20 || ch == 0x7f) {
            p++;
        } else {
            size_t l = u8len(ch);
            int w;
            if (l == 0 || l > tlen - p) l = 1;
            w = u8width(text + p, l);
            if ((size_t)w > cwidth) w = (int)cwidth;
            if (col + (size_t)w > cwidth) return p;
            col += (size_t)w;
            p += l;
        }
    }
    return p;
}

static size_t row_start_for(size_t target) {
    size_t i = 0, row = 0, col = 0, rs = 0;
    while (i < tlen && row < target) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\n') {
            i++;
            row++;
            col = 0;
            rs = i;
        } else if (ch == '\t') {
            size_t t = (col + 8) & ~(size_t)7;
            if (t >= cwidth) {
                i++;
                row++;
                col = 0;
                rs = i;
            } else {
                col = t;
                i++;
            }
        } else if (ch < 0x20 || ch == 0x7f) {
            i++;
        } else {
            size_t l = u8len(ch);
            int w;
            if (l == 0 || l > tlen - i) l = 1;
            w = u8width(text + i, l);
            if ((size_t)w > cwidth) w = (int)cwidth;
            if (col + (size_t)w > cwidth) {
                row++;
                col = 0;
                rs = i;
            }
            col += (size_t)w;
            i += l;
        }
    }
    return rs;
}

static size_t pos_in_row(size_t p, size_t col) {
    size_t c = 0;
    while (p < tlen) {
        unsigned char ch = (unsigned char)text[p];
        size_t l, w;
        if (ch == '\n') break;
        if (ch == '\t') {
            size_t t = (c + 8) & ~(size_t)7;
            if (t >= cwidth) break;
            l = 1;
            w = t - c;
        } else if (ch < 0x20 || ch == 0x7f) {
            l = 1;
            w = 0;
        } else {
            l = u8len(ch);
            if (l == 0 || l > tlen - p) l = 1;
            w = (size_t)u8width(text + p, l);
            if (w > cwidth) w = cwidth;
        }
        if (c + w > cwidth) break;
        if (c + w > col) break;
        c += w;
        p += l;
        if (c >= cwidth) break;
    }
    return p;
}

static void gotorow(size_t row, size_t col) {
    if (row < srow) mv(srow - row, 'A');
    else if (row > srow) mv(row - srow, 'B');
    ws("\r");
    mv(col, 'C');
    srow = row;
}

static void reserve_screen(void) {
    size_t i;
    gotorow(0, 0);
    for (i = 0; i < theight; i++) ws("\n");
    mv(theight, 'A');
    ws("\r");
    srow = 0;
}

static void rowput(const char *s, size_t n) {
    char *p;
    size_t want;
    if (!n) return;
    if (rlen > SIZE_MAX - n) oom();
    want = rlen + n;
    if (want > rcap) {
        size_t nc = rcap ? rcap : 256;
        while (nc < want) {
            if (nc > SIZE_MAX / 2) {
                nc = want;
                break;
            }
            nc *= 2;
        }
        p = realloc(rbuf, nc);
        if (!p) oom();
        rbuf = p;
        rcap = nc;
    }
    memcpy(rbuf + rlen, s, n);
    rlen += n;
}

static void rowspace(size_t n) {
    static const char sp[] = "        ";
    while (n) {
        size_t k = n > 8 ? 8 : n;
        rowput(sp, k);
        n -= k;
    }
}

static void append_gutter(size_t n, int show) {
    char b[32];
    int k;
    size_t len, pad;
    if (!gutter) return;
    if (!show) {
        rowspace(gutter);
        return;
    }
    k = snprintf(b, sizeof b, "%zu", n);
    if (k <= 0) {
        rowspace(gutter);
        return;
    }
    len = (size_t)k;
    if (len > sizeof b - 1) len = sizeof b - 1;
    pad = gdigits > len ? gdigits - len : 0;
    rowput("\x1b[2m", 4);
    rowspace(pad);
    rowput(b, len);
    rowput(" ", 1);
    rowput("\x1b[0m", 4);
}

static void buildrow(size_t a, size_t b, size_t ln, int show) {
    size_t i = a, col = 0;
    rlen = 0;
    append_gutter(ln, show);
    while (i < b) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\r' || (ch < 0x20 && ch != '\t') || ch == 0x7f) {
            i++;
        } else if (ch == '\t') {
            size_t t = (col + 8) & ~(size_t)7;
            if (t < cwidth) {
                rowspace(t - col);
                col = t;
            }
            i++;
        } else {
            size_t l = u8len(ch);
            int w;
            if (l == 0 || l > b - i) l = 1;
            w = u8width(text + i, l);
            if ((size_t)w > cwidth) w = (int)cwidth;
            rowput(text + i, l);
            col += (size_t)w;
            i += l;
        }
    }
}

static void cache_ready(void) {
    size_t i;
    if (!cvalid) {
        for (i = 0; i < crows; i++) ckind[i] = 0;
        cvalid = 1;
    }
    if (crows < trows) {
        char **np = realloc(crow, trows * sizeof *crow);
        size_t *nl;
        unsigned char *nk;
        if (!np) oom();
        crow = np;
        nl = realloc(clen, trows * sizeof *clen);
        if (!nl) oom();
        clen = nl;
        nk = realloc(ckind, trows * sizeof *ckind);
        if (!nk) oom();
        ckind = nk;
        for (i = crows; i < trows; i++) {
            crow[i] = NULL;
            clen[i] = 0;
            ckind[i] = 0;
        }
        crows = trows;
    }
}

static void draw_content(size_t row, int full) {
    char *p;
    if (ckind[row] == 1 && clen[row] == rlen && (!rlen || !memcmp(crow[row], rbuf, rlen))) return;
    if (rlen) {
        p = realloc(crow[row], rlen);
        if (!p) oom();
        crow[row] = p;
        memcpy(p, rbuf, rlen);
    }
    clen[row] = rlen;
    ckind[row] = 1;
    gotorow(row, 0);
    wr(rbuf, rlen);
    if (!full) ws("\x1b[K");
}

static void draw_tilde(size_t row) {
    if (ckind[row] == 2) return;
    if (!crow[row]) {
        crow[row] = malloc(1);
        if (!crow[row]) oom();
    }
    crow[row][0] = '~';
    clen[row] = 1;
    ckind[row] = 2;
    gotorow(row, 0);
    ws("\x1b[K\x1b[39m~\x1b[0m");
}

static void status_bar(void);

static void render(void) {
    size_t p, row, q, e, ar, ac, vr, cr, cc, lr, lc, ln;
    int nlrow = 0;
    size_t og = gutter, oc = cwidth;
    setlayout();
    if (gutter != og || cwidth != oc) cvalid = 0;
    vpos(cur, &ar, &ac);
    if (ar < vrow) vr = ar > trows / 2 ? ar - trows / 2 : 0;
    else if (ar - vrow >= trows) vr = ar - (trows - 1);
    else vr = vrow;
    vrow = vr;
    anchor = row_start_for(vr);
    cr = ar - vr;
    cc = ac;
    if (cc >= cwidth) cc = cwidth - 1;
    cache_ready();
    p = anchor;
    row = 0;
    ln = lineno(anchor);
    for (;;) {
        int start;
        q = nextrow(p);
        e = q > p && text[q - 1] == '\n' ? q - 1 : q;
        lr = 0;
        lc = 0;
        if (e > p) scan(text + p, e - p, &lr, &lc);
        nlrow = q > p && text[q - 1] == '\n';
        start = p == 0 || text[p - 1] == '\n';
        buildrow(p, e, ln, start && e > p);
        draw_content(row, lc == cwidth);
        if (row + 1 >= trows || q >= tlen) break;
        if (nlrow) ln++;
        p = q;
        row++;
    }
    if (q >= tlen) {
        if (e < q && row + 1 < trows) {
            rlen = 0;
            rowspace(gutter);
            row++;
            draw_content(row, 0);
        }
        while (row + 1 < trows) {
            row++;
            draw_tilde(row);
        }
    }
    status_bar();
    gotorow(cr, gutter + cc);
}

static size_t prevc(size_t p) {
    do p--; while (p && ((unsigned char)text[p] & 0xC0) == 0x80);
    return p;
}

static size_t nextc(size_t p) {
    do p++; while (p < tlen && ((unsigned char)text[p] & 0xC0) == 0x80);
    return p;
}

static size_t ccount(size_t a, size_t b) {
    size_t n = 0;
    while (a < b) {
        if (((unsigned char)text[a] & 0xC0) != 0x80) n++;
        a++;
    }
    return n;
}

static size_t adv(size_t p, size_t n, size_t lim) {
    while (n && p < lim) {
        p++;
        while (p < lim && ((unsigned char)text[p] & 0xC0) == 0x80) p++;
        n--;
    }
    return p;
}

static void undo(void) {
    Hist *e;
    if (!hist_at) return;
    hist_at--;
    e = &hist[hist_at];
    if (e->ins) {
        zap(e->pos, e->ins);
        cur = e->pos;
    } else {
        put(e->pos, e->data, e->del);
        cur = e->pos;
    }
    render();
}

static void redo(void) {
    Hist *e;
    if (hist_at >= hist_n) return;
    e = &hist[hist_at];
    hist_at++;
    if (e->ins) {
        put(e->pos, e->data, e->ins);
        cur = e->pos + e->ins;
    } else {
        zap(e->pos, e->del);
        cur = e->pos;
    }
    render();
}

static void resize_view(void) {
    winched = 0;
    gotorow(0, 0);
    getsize();
    setlayout();
    reserve_screen();
    vrow = rowat(anchor);
    cvalid = 0;
    render();
}

static void resume_view(void) {
    srow = 0;
    ws("\r");
    resize_view();
}

static void suspend_self(void) {
    tstp_req = 0;
#ifdef SIGTSTP
    {
        struct sigaction sa;
        flushout();
        restore();
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = SIG_DFL;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTSTP, &sa, NULL);
        raise(SIGTSTP);
        catchsig();
        setraw();
        resume_view();
    }
#endif
}

static int getb(void) {
    unsigned char c;
    flushout();
    if (pushback >= 0) {
        int p = pushback;
        pushback = -1;
        return p;
    }
    if (tstp_req) return K_SUSPEND;
    if (winched) return K_RESIZE;
    for (;;) {
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 1) return c;
        if (n < 0 && errno == EINTR) {
            if (tstp_req) return K_SUSPEND;
            if (winched) return K_RESIZE;
            continue;
        }
        return -1;
    }
}

static int ready(int ms) {
    fd_set f;
    struct timeval tv;
    int r;
    if (pushback >= 0) return 1;
    FD_ZERO(&f);
    FD_SET(STDIN_FILENO, &f);
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    r = select(STDIN_FILENO + 1, &f, NULL, NULL, &tv);
    if (r < 0 && errno == EINTR) return 1;
    return r > 0;
}

static int key(void) {
    int c = getb();
    char s[16];
    size_t n = 0;
    if (c == K_RESIZE || c == K_SUSPEND) return c;
    if (c < 0) return K_EOF;
    if (c != 0x1b) return c;
    if (!ready(30)) return K_ESC;
    c = getb();
    if (c == K_RESIZE || c == K_SUSPEND) return c;
    if (c != '[' && c != 'O') {
        pushback = c;
        return K_ESC;
    }
    for (;;) {
        int d;
        if (!ready(30)) return K_ESC;
        d = getb();
        if (d == K_RESIZE || d == K_SUSPEND) return d;
        if (d < 0) return K_ESC;
        if (n + 1 < sizeof s) s[n++] = (char)d;
        if (d >= 0x40 && d <= 0x7e) break;
    }
    s[n] = 0;
    if (!strcmp(s, "A")) return K_UP;
    if (!strcmp(s, "B")) return K_DOWN;
    if (!strcmp(s, "C")) return K_RIGHT;
    if (!strcmp(s, "D")) return K_LEFT;
    if (!strcmp(s, "3~")) return K_DEL;
    if (!strcmp(s, "5~")) return K_PGUP;
    if (!strcmp(s, "6~")) return K_PGDN;
    if (!strcmp(s, "H") || !strcmp(s, "1~") || !strcmp(s, "7~")) return K_HOME;
    if (!strcmp(s, "F") || !strcmp(s, "4~") || !strcmp(s, "8~")) return K_END;
    return K_NONE;
}

static size_t strw(const char *s, size_t n) {
    size_t i = 0, w = 0;
    while (i < n) {
        unsigned char ch = (unsigned char)s[i];
        size_t l = u8len(ch);
        if (ch < 0x20 || ch == 0x7f) {
            i++;
            continue;
        }
        if (l == 0 || l > n - i) l = 1;
        w += (size_t)u8width(s + i, l);
        i += l;
    }
    return w;
}

static size_t tailat(const char *s, size_t n, size_t avail) {
    size_t total = strw(s, n);
    size_t i = 0, w = 0;
    if (total <= avail) return 0;
    while (i < n && total - w > avail) {
        unsigned char ch = (unsigned char)s[i];
        size_t l = u8len(ch);
        if (ch < 0x20 || ch == 0x7f) {
            i++;
            continue;
        }
        if (l == 0 || l > n - i) l = 1;
        w += (size_t)u8width(s + i, l);
        i += l;
    }
    return i;
}

static size_t lineno(size_t p) {
    size_t n = 1, i;
    for (i = 0; i < p && i < tlen; i++) {
        if (text[i] == '\n') n++;
    }
    return n;
}

static void padspace(size_t n) {
    while (n) {
        size_t k = n > 32 ? 32 : n;
        wr("                                ", k);
        n -= k;
    }
}

static void status_bar(void) {
    const char *name = path ? path : "";
    const char *slash = strrchr(name, '/');
    char pos[64];
    size_t w, pw, avail, used, nl, st, room, ps;
    if (slash && slash[1]) name = slash + 1;
    if (!name[0]) name = "untitled";
    snprintf(pos, sizeof pos, "%zu,%zu", lineno(cur), ccount(bol(cur), cur) + 1);
    pw = strw(pos, strlen(pos));
    w = twidth > 4 ? twidth - 1 : twidth;
    avail = w > pw + 2 ? w - pw - 2 : 0;
    gotorow(trows, 0);
    ws("\x1b[1;7m ");
    used = 1;
    nl = strlen(name);
    st = tailat(name, nl, avail);
    if (nl > st) {
        wr(name + st, nl - st);
        used += strw(name + st, nl - st);
    }
    if (dirty && used + 4 + pw + 1 <= w) {
        ws(" [+]");
        used += 4;
    }
    if (w > used + pw) {
        padspace(w - used - pw);
        ws(pos);
        used = w;
    } else {
        room = w > used ? w - used : 0;
        ps = tailat(pos, strlen(pos), room);
        if (strlen(pos) > ps) {
            wr(pos + ps, strlen(pos) - ps);
            used += strw(pos + ps, strlen(pos) - ps);
        }
    }
    if (used < twidth) padspace(twidth - used);
    ws("\x1b[0m");
}

static void status_draw(const char *prompt, const char *s, size_t n) {
    size_t pw = strw(prompt, strlen(prompt));
    size_t avail = twidth > pw + 1 ? twidth - pw - 1 : 0;
    size_t start = tailat(s, n, avail);
    gotorow(trows, 0);
    ws("\x1b[K");
    ws(prompt);
    if (n > start) wr(s + start, n - start);
}

static void status_clear(void) {
    gotorow(trows, 0);
    ws("\x1b[K");
}

static char *ask(const char *prompt, const char *init, int *ok) {
    char *s = NULL;
    size_t n = 0, c = 0;
    if (init && init[0]) {
        n = strlen(init);
        c = n;
        s = malloc(c);
        if (!s) oom();
        memcpy(s, init, n);
    }
    for (;;) {
        int k;
        status_draw(prompt, s, n);
        k = key();
        if (k == K_RESIZE) {
            resize_view();
            continue;
        }
        if (k == K_SUSPEND) {
            suspend_self();
            continue;
        }
        if (k == K_ESC || k == K_EOF) {
            *ok = 0;
            status_clear();
            free(s);
            return NULL;
        }
        if (k == '\r' || k == '\n') {
            *ok = 1;
            status_clear();
            if (n == c) {
                char *p = realloc(s, n + 1);
                if (!p) {
                    free(s);
                    oom();
                }
                s = p;
            }
            s[n] = 0;
            return s;
        }
        if (k == 0x7f) {
            if (n) {
                do {
                    n--;
                } while (n && ((unsigned char)s[n] & 0xC0) == 0x80);
            }
        } else if (k >= 0x20 && k <= 0xff && k != 0x7f) {
            if (n == c) {
                char *p;
                size_t nc;
                if (c > SIZE_MAX / 2) oom();
                nc = c ? c * 2 : 64;
                p = realloc(s, nc);
                if (!p) {
                    free(s);
                    oom();
                }
                s = p;
                c = nc;
            }
            s[n++] = (char)k;
        }
    }
}

static int askyn(void) {
    int r;
    for (;;) {
        int k;
        status_draw("", "save changes? [y/n]", 19);
        k = key();
        if (k == K_RESIZE) {
            resize_view();
            continue;
        }
        if (k == K_SUSPEND) {
            suspend_self();
            continue;
        }
        if (k == 'y' || k == 'Y') {
            r = 1;
            break;
        }
        if (k == 'n' || k == 'N') {
            r = 0;
            break;
        }
        if (k == K_ESC || k == K_EOF) {
            r = -1;
            break;
        }
    }
    status_clear();
    return r;
}

static void notice(const char *m) {
    status_draw("", m, strlen(m));
    for (;;) {
        int k = key();
        if (k == K_RESIZE) {
            resize_view();
            status_draw("", m, strlen(m));
            continue;
        }
        if (k == K_SUSPEND) {
            suspend_self();
            status_draw("", m, strlen(m));
            continue;
        }
        if (k != K_NONE) break;
    }
    status_clear();
    render();
}

static int writeall(int fd) {
    size_t off = 0;
    while (off < tlen) {
        ssize_t w = write(fd, text + off, tlen - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return errno;
        }
        if (w == 0) return EIO;
        off += (size_t)w;
    }
    return 0;
}

static int save(void) {
    struct stat st;
    int have = stat(path, &st) == 0;
    char *rp = have ? realpath(path, NULL) : NULL;
    const char *dst = rp ? rp : path;
    int fd;
    int e = 0;
    if (have && access(dst, W_OK) < 0) {
        e = errno;
        free(rp);
        return e;
    }
    if (have && !S_ISREG(st.st_mode)) {
        fd = open(dst, O_WRONLY, 0);
        if (fd < 0) {
            e = errno;
        } else {
            e = writeall(fd);
            if (close(fd) < 0 && !e) e = errno;
        }
        free(rp);
        if (e) return e;
        dirty = 0;
        return 0;
    }
    {
        const char *slash = strrchr(dst, '/');
        size_t dlen = slash ? (size_t)(slash - dst) + 1 : 0;
        char *tmp = malloc(dlen + 12);
        if (!tmp) oom();
        if (dlen) memcpy(tmp, dst, dlen);
        memcpy(tmp + dlen, ".tedXXXXXX", 11);
        fd = mkstemp(tmp);
        if (fd < 0) {
            e = errno;
            free(tmp);
            free(rp);
            return e;
        }
        if (have) {
            fchmod(fd, st.st_mode & 07777);
        } else {
            mode_t m = umask(0);
            umask(m);
            fchmod(fd, 0666 & ~m);
        }
        e = writeall(fd);
        if (!e && fsync(fd) < 0) e = errno;
        if (close(fd) < 0 && !e) e = errno;
        if (!e && rename(tmp, dst) < 0) e = errno;
        if (e) unlink(tmp);
        free(tmp);
    }
    free(rp);
    if (e) return e;
    dirty = 0;
    return 0;
}

static void find(void) {
    int ok = 0;
    char *q;
    q = ask("find: ", lastfind, &ok);
    if (ok && q && q[0]) {
        size_t qn = strlen(q);
        size_t start = cur;
        size_t pos = SIZE_MAX;
        size_t i;
        if (cur < tlen && qn <= tlen - cur && !memcmp(text + cur, q, qn)) start = nextc(cur);
        if (qn <= tlen) {
            for (i = start; i <= tlen - qn; i++) {
                if (!memcmp(text + i, q, qn)) {
                    pos = i;
                    break;
                }
            }
            if (pos == SIZE_MAX) {
                for (i = 0; i < start && i <= tlen - qn; i++) {
                    if (!memcmp(text + i, q, qn)) {
                        pos = i;
                        break;
                    }
                }
            }
        }
        if (pos != SIZE_MAX) {
            while (pos && ((unsigned char)text[pos] & 0xC0) == 0x80) pos--;
            cur = pos;
        }
        free(lastfind);
        lastfind = q;
        q = NULL;
    }
    free(q);
    render();
}

static void cutline(void) {
    size_t ol = bol(cur);
    size_t e = eol(cur);
    size_t n = e - ol;
    if (e < tlen) n++;
    if (!n) return;
    setcut(text + ol, n);
    hist_add(ol, 0, n, text + ol);
    cur = ol;
    zap(ol, n);
    render();
}

static void pasteline(void) {
    if (!cutlen) return;
    hist_add(cur, cutlen, 0, cut);
    put(cur, cut, cutlen);
    render();
}

static const char helptext[] =
    "Ted 0.1 a minimal terminal text editor\n"
    "\n"
    "ctrl-s  save\n"
    "ctrl-x  exit\n"
    "ctrl-f  find\n"
    "ctrl-k  cut line\n"
    "ctrl-u  paste\n"
    "ctrl-h  help\n"
    "arrows  move\n"
    "backspace  delete left\n"
    "delete  delete right\n"
    "\n"
    "esc  close help\n";

static void showhelp(void) {
    const char *p = helptext;
    for (;;) {
        const char *page = p;
        size_t row = 0;
        cvalid = 0;
        gotorow(0, 0);
        while (*p && row < trows) {
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            wr(p, n);
            ws("\x1b[K\n");
            row++;
            p = e ? e + 1 : p + n;
        }
        ws("\x1b[J");
        srow = row;
        if (*p) status_draw("", "more", 4);
        else status_clear();
        for (;;) {
            int k = key();
            if (k == K_RESIZE) {
                resize_view();
                return;
            }
            if (k == K_SUSPEND) {
                suspend_self();
                p = page;
                status_clear();
                break;
            }
            if (k == K_ESC || k == K_EOF) {
                status_clear();
                render();
                return;
            }
            if (*p) break;
        }
    }
}

static int save_notice(void) {
    int e = save();
    if (e) {
        char m[256];
        snprintf(m, sizeof m, "save failed: %s", strerror(e));
        notice(m);
        return 0;
    }
    return 1;
}

static int confirm_quit(void) {
    if (dirty) {
        int r = askyn();
        if (r < 0) return 0;
        if (r == 1 && !save_notice()) return 0;
    }
    return 1;
}

static void leave(void) {
    gotorow(trows, 0);
    ws("\x1b[K\n");
    flushout();
}

static void lineup(void) {
    size_t ls = bol(cur);
    size_t ps;
    size_t idx;
    if (!ls) return;
    ps = bol(ls - 1);
    idx = ccount(ls, cur);
    cur = adv(ps, idx, ls - 1);
    render();
}

static void linedown(void) {
    size_t ls = bol(cur);
    size_t le = eol(cur);
    size_t ns;
    size_t idx;
    if (le >= tlen) return;
    ns = le + 1;
    idx = ccount(ls, cur);
    cur = adv(ns, idx, eol(ns));
    render();
}

static void pagemove(int dir) {
    size_t ar, ac, maxrow, step, tr;
    vpos(cur, &ar, &ac);
    if (ac >= cwidth) ac = cwidth - 1;
    maxrow = rowat(tlen);
    step = trows > 1 ? trows - 1 : 1;
    if (dir > 0) {
        size_t maxv = maxrow >= trows - 1 ? maxrow - (trows - 1) : 0;
        tr = ar + step;
        if (tr > maxrow) tr = maxrow;
        vrow += step;
        if (vrow > maxv) vrow = maxv;
    } else {
        if (!ar) return;
        tr = ar > step ? ar - step : 0;
        vrow = vrow > step ? vrow - step : 0;
    }
    cur = pos_in_row(row_start_for(tr), ac);
    render();
}

static void redraw_screen(void) {
    ws("\x1b[H");
    srow = 0;
    cvalid = 0;
    render();
}

static void load(void) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) return;
        restore();
        fprintf(stderr, "can't open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    for (;;) {
        ssize_t n;
        reserve(4096);
        n = read(fd, text + tlen, tcap - tlen);
        if (n < 0) {
            if (errno == EINTR) continue;
            restore();
            fprintf(stderr, "can't read %s: %s\n", path, strerror(errno));
            close(fd);
            exit(1);
        }
        if (n == 0) break;
        tlen += (size_t)n;
    }
    close(fd);
}

static void edit(void) {
    for (;;) {
        int k;
        if (winched) {
            winched = 0;
            resize_view();
        }
        k = key();
        if (k == K_RESIZE) {
            winched = 0;
            resize_view();
            continue;
        }
        if (k == K_SUSPEND) {
            suspend_self();
            continue;
        }
        if (k == K_EOF) return;
        if (k == 0x13) {
            if (save_notice()) render();
        } else if (k == 0x18) {
            if (confirm_quit()) {
                leave();
                return;
            }
            render();
        } else if (k == 0x06) {
            find();
        } else if (k == 0x0b) {
            cutline();
        } else if (k == 0x15) {
            pasteline();
        } else if (k == 0x08) {
            showhelp();
        } else if (k == 0x1a) {
            undo();
        } else if (k == 0x19) {
            redo();
        } else if (k == 0x7f) {
            if (cur) {
                size_t p = prevc(cur);
                hist_add(p, 0, cur - p, text + p);
                zap(p, cur - p);
                render();
            }
        } else if (k == K_DEL) {
            if (cur < tlen) {
                size_t q = nextc(cur);
                hist_add(cur, 0, q - cur, text + cur);
                zap(cur, q - cur);
                render();
            }
        } else if (k == K_LEFT) {
            if (cur) {
                cur = prevc(cur);
                render();
            }
        } else if (k == K_RIGHT) {
            if (cur < tlen) {
                cur = nextc(cur);
                render();
            }
        } else if (k == K_UP) {
            lineup();
        } else if (k == K_DOWN) {
            linedown();
        } else if (k == K_PGUP) {
            pagemove(-1);
        } else if (k == K_PGDN) {
            pagemove(1);
        } else if (k == 0x0c) {
            redraw_screen();
        } else if (k == K_HOME) {
            size_t b = bol(cur);
            if (b != cur) {
                cur = b;
                render();
            }
        } else if (k == K_END) {
            size_t b = eol(cur);
            if (b != cur) {
                cur = b;
                render();
            }
        } else if (k == '\r' || k == '\n') {
            hist_add(cur, 1, 0, "\n");
            put(cur, "\n", 1);
            render();
        } else if ((k >= 0x20 && k <= 0xff && k != 0x7f) || k == '\t') {
            char c = (char)k;
            hist_add(cur, 1, 0, &c);
            put(cur, &c, 1);
            render();
        }
    }
}

static char *readline_prompt(void) {
    char *s = NULL;
    size_t n = 0, c = 0;
    flushout();
    for (;;) {
        char ch;
        ssize_t r = read(STDIN_FILENO, &ch, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) {
            if (!n) {
                free(s);
                return NULL;
            }
            break;
        }
        if (ch == '\n') break;
        if (n == c) {
            char *p;
            size_t nc;
            if (c > SIZE_MAX / 2) oom();
            nc = c ? c * 2 : 64;
            p = realloc(s, nc);
            if (!p) {
                free(s);
                oom();
            }
            s = p;
            c = nc;
        }
        s[n++] = ch;
    }
    while (n && s[n - 1] == '\r') n--;
    if (n == c) {
        char *p = realloc(s, n + 1);
        if (!p) {
            free(s);
            oom();
        }
        s = p;
    }
    s[n] = 0;
    return s;
}

int main(int argc, char **argv) {
    setlocale(LC_CTYPE, "");
    if (argc > 1) {
        path = argv[1];
    } else {
        for (;;) {
            char *line;
            ws("file: ");
            line = readline_prompt();
            if (!line) return 0;
            if (line[0]) {
                path = line;
                break;
            }
            free(line);
        }
    }
    catchsig();
    setraw();
    load();
    getsize();
    reserve_screen();
    anchor = 0;
    vrow = 0;
    render();
    edit();
    flushout();
    restore();
    return 0;
}
