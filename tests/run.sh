#!/bin/sh
set -u

TED=${1:-./ted}
case $TED in
    /*) ;;
    *) TED=$(pwd)/${TED#./} ;;
esac

TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
FAIL=0
F=$TMP/f
W=$TMP/want

bad() { echo "FAIL: $1"; FAIL=1; }

check() {
    cmp -s "$F" "$W" || bad "$1"
}

if [ ! -x "$TED" ]; then
    echo "no binary at $TED"
    exit 1
fi

printf 'hello\nworld\n' > "$F"
printf '\033[C\033[CX\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'heXllo\nworld\n' > "$W"
check "insert in middle"

printf 'a\303\251b' > "$F"
printf '\033[C\033[C\177\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'ab' > "$W"
check "utf-8 backspace"

printf 'one\ntwo\n' > "$F"
printf '\013\025\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'one\ntwo\n' > "$W"
check "cut and paste line"

printf 'abc abc abc\n' > "$F"
printf '\006abc\r\006\rX\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'abc abc Xabc\n' > "$W"
check "find next"

printf '' > "$F"
printf 'abc\032\032\032\023\030' | "$TED" "$F" >/dev/null 2>&1
printf '' > "$W"
check "undo"

printf '' > "$F"
printf 'abc\032\032\031\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'ab' > "$W"
check "redo"

printf 'hello' > "$F"
printf '\033[F\033[H\033[C\033[C\033[HX\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'Xhello' > "$W"
check "home"

printf 'hello' > "$F"
printf '\033[FX\023\030' | "$TED" "$F" >/dev/null 2>&1
printf 'helloX' > "$W"
check "end"

mk40() {
    : > "$F"
    i=0
    while [ "$i" -lt 40 ]; do
        printf 'line%02d\n' "$i" >> "$F"
        i=$((i + 1))
    done
}

mk40
printf '\033[6~X\023\030' | "$TED" "$F" >/dev/null 2>&1
[ "$(sed -n '23p' "$F")" = "Xline22" ] || bad "page down"

mk40
printf '\033[6~\033[5~Y\023\030' | "$TED" "$F" >/dev/null 2>&1
[ "$(sed -n '1p' "$F")" = "Yline00" ] || bad "page up"

mk40
i=0
{
    while [ "$i" -lt 30 ]; do
        printf '\033[B'
        i=$((i + 1))
    done
    printf 'X\023\030'
} | "$TED" "$F" >/dev/null 2>&1
[ "$(sed -n '31p' "$F")" = "Xline30" ] || bad "scroll with arrows"

printf 'keep' > "$F"
printf 'Q\030n' | "$TED" "$F" >/dev/null 2>&1
printf 'keep' > "$W"
check "discard changes"

printf 'z' > "$F"
printf 'Q\030y' | "$TED" "$F" >/dev/null 2>&1
printf 'Qz' > "$W"
check "save changes"

if [ "$(id -u)" -ne 0 ]; then
    printf 'old' > "$F"
    chmod 444 "$F"
    printf 'Q\023 \030n' | "$TED" "$F" >/dev/null 2>&1
    chmod 644 "$F"
    printf 'old' > "$W"
    check "failed save keeps file"
fi

printf 'target' > "$TMP/real"
ln -sf "$TMP/real" "$TMP/link"
printf 'X\023\030' | "$TED" "$TMP/link" >/dev/null 2>&1
F=$TMP/real
printf 'Xtarget' > "$W"
check "save through symlink"
[ -L "$TMP/link" ] || bad "symlink replaced"
F=$TMP/f

(cd "$TMP" && printf 'n.txt\nhi\023\030' | "$TED" >/dev/null 2>&1)
F=$TMP/n.txt
printf 'hi' > "$W"
check "file prompt"
F=$TMP/f

if "$TED" "$TMP" </dev/null >/dev/null 2>&1; then
    bad "directory should fail to open"
fi

OUT=$(printf '\010' | "$TED" "$F" 2>/dev/null | tr -d '\r')
case $OUT in
    *"ctrl-s  save"*) ;;
    *) bad "help text" ;;
esac

if [ "$FAIL" -eq 0 ]; then
    echo "all tests passed"
fi
exit "$FAIL"
