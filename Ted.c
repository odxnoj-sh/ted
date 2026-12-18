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
static char *lastfind;
static volatile sig_atomic_t winched;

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

enum { K_NONE = 256, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_DEL, K_HOME, K_END, K_ESC, K_EOF, K_RESIZE };

static void wr(const char *s, size_t n) {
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

static void getwidth(void) {
    struct winsize w;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0 && w.ws_col > 0) {
        twidth = w.ws_col;
        return;
    }
    if (ioctl(STDIN_FILENO, TIOCGWINSZ, &w) == 0 && w.ws_col > 0) twidth = w.ws_col;
}

static void oom(void) {
    restore();
    ws("out of memory\n");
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
            if (t >= twidth) {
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
            if ((size_t)w > twidth) w = (int)twidth;
            if (c + (size_t)w > twidth) {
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

static size_t srows(const char *s) {
    size_t r = 0, c = 0;
    scan(s, strlen(s), &r, &c);
    return r;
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

static void gotoline(void) {
    size_t ls = bol(cur);
    size_t lr, lc, cr, cc;
    vpos(ls, &lr, &lc);
    vpos(cur, &cr, &cc);
    mv(cr - lr, 'A');
    ws("\r");
}

static void moveto(size_t a, size_t b) {
    size_t ar, ac, br, bc;
    vpos(a, &ar, &ac);
    vpos(b, &br, &bc);
    if (br > ar) mv(br - ar, 'B');
    else if (br < ar) mv(ar - br, 'A');
    ws("\r");
    mv(bc, 'C');
}

static void wrline(size_t a, size_t b) {
    size_t s = a, i;
    for (i = a; i < b; i++) {
        if (text[i] == '\r') {
            if (i > s) wr(text + s, i - s);
            s = i + 1;
        }
    }
    if (b > s) wr(text + s, b - s);
}

static void redraw(size_t anchor, size_t up) {
    size_t er = 0, ec = 0, cr = 0, cc = 0;
    size_t p = anchor;
    size_t base;
    scan(text + anchor, tlen - anchor, &er, &ec);
    scan(text + anchor, cur - anchor, &cr, &cc);
    mv(up, 'A');
    ws("\r");
    while (p < tlen) {
        size_t e = eol(p);
        size_t lr = 0, lc = 0;
        scan(text + p, e - p, &lr, &lc);
        wrline(p, e);
        if (lc != twidth) ws("\x1b[K");
        if (e < tlen) {
            ws("\n");
            p = e + 1;
        } else {
            p = e;
        }
    }
    base = er;
    if (ec == twidth) {
        ws(" \b");
        base++;
    }
    ws("\x1b[J");
    mv(base - cr, 'A');
    ws("\r");
    mv(cc, 'C');
}

static void redraw_edit(size_t oldrow, size_t oldline) {
    size_t nl = bol(cur);
    size_t anchor = nl < oldline ? nl : oldline;
    redraw(anchor, oldrow - rowat(anchor));
}

static void undo(void) {
    Hist *e;
    size_t orow, ol;
    if (!hist_at) return;
    orow = rowat(cur);
    ol = bol(cur);
    hist_at--;
    e = &hist[hist_at];
    if (e->ins) {
        zap(e->pos, e->ins);
        cur = e->pos;
    } else {
        put(e->pos, e->data, e->del);
        cur = e->pos;
    }
    redraw_edit(orow, ol);
}

static void redo(void) {
    Hist *e;
    size_t orow, ol;
    if (hist_at >= hist_n) return;
    orow = rowat(cur);
    ol = bol(cur);
    e = &hist[hist_at];
    hist_at++;
    if (e->ins) {
        put(e->pos, e->data, e->ins);
        cur = e->pos + e->ins;
    } else {
        zap(e->pos, e->del);
        cur = e->pos;
    }
    redraw_edit(orow, ol);
}

static void resize(void) {
    size_t a = bol(cur);
    size_t up = rowat(cur) - rowat(a);
    getwidth();
    redraw(a, up);
}

static int getb(void) {
    unsigned char c;
    if (pushback >= 0) {
        int p = pushback;
        pushback = -1;
        return p;
    }
    for (;;) {
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 1) return c;
        if (n < 0 && errno == EINTR) {
            if (winched) return K_RESIZE;
            continue;
        }
        return -1;
    }
}

static int ready(int ms) {
    fd_set f;
    struct timeval tv;
    if (pushback >= 0) return 1;
    FD_ZERO(&f);
    FD_SET(STDIN_FILENO, &f);
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select(STDIN_FILENO + 1, &f, NULL, NULL, &tv) > 0;
}

static int key(void) {
    int c = getb();
    char s[16];
    size_t n = 0;
    if (c == K_RESIZE) return K_RESIZE;
    if (c < 0) return K_EOF;
    if (c != 0x1b) return c;
    if (!ready(30)) return K_ESC;
    c = getb();
    if (c != '[' && c != 'O') {
        pushback = c;
        return K_ESC;
    }
    for (;;) {
        int d;
        if (!ready(30)) return K_ESC;
        d = getb();
        if (d == K_RESIZE) return K_RESIZE;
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
    if (!strcmp(s, "H") || !strcmp(s, "1~") || !strcmp(s, "7~")) return K_HOME;
    if (!strcmp(s, "F") || !strcmp(s, "4~") || !strcmp(s, "8~")) return K_END;
    return K_NONE;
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
        ws("\r\x1b[K");
        ws(prompt);
        if (n) wr(s, n);
        k = key();
        if (k == K_ESC || k == K_EOF) {
            *ok = 0;
            ws("\r\x1b[K");
            free(s);
            return NULL;
        }
        if (k == '\r' || k == '\n') {
            *ok = 1;
            ws("\r\x1b[K");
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
    for (;;) {
        int k;
        ws("\r\x1b[Ksave changes? [y/n]");
        k = key();
        if (k == 'y' || k == 'Y') return 1;
        if (k == 'n' || k == 'N') return 0;
        if (k == K_ESC || k == K_EOF) return -1;
    }
}

static void notice(size_t a, const char *m) {
    gotoline();
    ws("\r\x1b[K");
    ws(m);
    for (;;) {
        int k = key();
        if (k != K_NONE) break;
    }
    redraw(a, 0);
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
    size_t a = bol(cur);
    int ok = 0;
    char *q;
    gotoline();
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
    redraw(a, 0);
}

static void cutline(void) {
    size_t orow = rowat(cur);
    size_t ol = bol(cur);
    size_t e = eol(cur);
    size_t n = e - ol;
    if (e < tlen) n++;
    if (!n) return;
    setcut(text + ol, n);
    hist_add(ol, 0, n, text + ol);
    cur = ol;
    zap(ol, n);
    redraw_edit(orow, ol);
}

static void pasteline(void) {
    size_t orow;
    size_t ol;
    if (!cutlen) return;
    orow = rowat(cur);
    ol = bol(cur);
    hist_add(cur, cutlen, 0, cut);
    put(cur, cut, cutlen);
    redraw_edit(orow, ol);
}

static const char helptext[] =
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
    size_t a = bol(cur);
    size_t up = srows(helptext);
    gotoline();
    ws("\x1b[J");
    ws(helptext);
    for (;;) {
        int k = key();
        if (k == K_ESC || k == K_EOF) break;
    }
    redraw(a, up);
}

static void lineup(void) {
    size_t o = cur;
    size_t ls = bol(cur);
    size_t ps;
    size_t idx;
    if (!ls) return;
    ps = bol(ls - 1);
    idx = ccount(ls, cur);
    cur = adv(ps, idx, ls - 1);
    moveto(o, cur);
}

static void linedown(void) {
    size_t o = cur;
    size_t ls = bol(cur);
    size_t le = eol(cur);
    size_t ns;
    size_t idx;
    if (le >= tlen) return;
    ns = le + 1;
    idx = ccount(ls, cur);
    cur = adv(ns, idx, eol(ns));
    moveto(o, cur);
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
            resize();
        }
        k = key();
        if (k == K_RESIZE) {
            winched = 0;
            resize();
            continue;
        }
        if (k == K_EOF) return;
        if (k == 0x13) {
            size_t a = bol(cur);
            int e = save();
            if (e) {
                char m[256];
                snprintf(m, sizeof m, "save failed: %s", strerror(e));
                notice(a, m);
            }
        } else if (k == 0x18) {
            if (dirty) {
                size_t a = bol(cur);
                int r;
                gotoline();
                r = askyn();
                if (r < 0) {
                    ws("\r\x1b[K");
                    redraw(a, 0);
                    continue;
                }
                if (r == 1) {
                    int e = save();
                    if (e) {
                        char m[256];
                        snprintf(m, sizeof m, "save failed: %s", strerror(e));
                        notice(a, m);
                        continue;
                    }
                }
                ws("\r\x1b[K");
                redraw(a, 0);
            }
            moveto(cur, tlen);
            ws("\n");
            return;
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
                size_t orow = rowat(cur);
                size_t ol = bol(cur);
                size_t p = prevc(cur);
                hist_add(p, 0, cur - p, text + p);
                zap(p, cur - p);
                redraw_edit(orow, ol);
            }
        } else if (k == K_DEL) {
            if (cur < tlen) {
                size_t orow = rowat(cur);
                size_t ol = bol(cur);
                size_t q = nextc(cur);
                hist_add(cur, 0, q - cur, text + cur);
                zap(cur, q - cur);
                redraw_edit(orow, ol);
            }
        } else if (k == K_LEFT) {
            if (cur) {
                size_t o = cur;
                cur = prevc(cur);
                moveto(o, cur);
            }
        } else if (k == K_RIGHT) {
            if (cur < tlen) {
                size_t o = cur;
                cur = nextc(cur);
                moveto(o, cur);
            }
        } else if (k == K_UP) {
            lineup();
        } else if (k == K_DOWN) {
            linedown();
        } else if (k == K_HOME) {
            size_t o = cur;
            size_t b = bol(cur);
            if (b != cur) {
                cur = b;
                moveto(o, cur);
            }
        } else if (k == K_END) {
            size_t o = cur;
            size_t b = eol(cur);
            if (b != cur) {
                cur = b;
                moveto(o, cur);
            }
        } else if (k == '\r' || k == '\n') {
            size_t orow = rowat(cur);
            size_t ol = bol(cur);
            hist_add(cur, 1, 0, "\n");
            put(cur, "\n", 1);
            redraw_edit(orow, ol);
        } else if ((k >= 0x20 && k <= 0xff && k != 0x7f) || k == '\t') {
            size_t orow = rowat(cur);
            size_t ol = bol(cur);
            char c = (char)k;
            hist_add(cur, 1, 0, &c);
            put(cur, &c, 1);
            redraw_edit(orow, ol);
        }
    }
}

static char *readline_prompt(void) {
    char *s = NULL;
    size_t n = 0, c = 0;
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
    getwidth();
    redraw(0, 0);
    edit();
    restore();
    return 0;
}
