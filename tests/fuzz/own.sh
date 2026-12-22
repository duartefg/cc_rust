#!/bin/bash
# Usage: tests/fuzz/own.sh [FIRST_SEED] [COUNT]   (environment: CC_RUST, default ./cc_rust)
# Compiles random programs from own_gen.py. The free() calls that cc_rust inserts must not
# make a valid program free anything twice or use freed memory. Wrong programs that it
# accepts are only counted. Failing seeds are kept in build/fuzz_own/.
FIRST=${1:-1}
COUNT=${2:-60}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
WORK=${WORK:-$ROOT/build/fuzz_own}
mkdir -p "$WORK"
export ASAN_OPTIONS=detect_leaks=0

cat > "$WORK/touch.c" <<'C'
#include <stdlib.h>
static volatile int sink;
void touch(const char *p) { sink = p[0]; }
C
gcc -fsanitize=address -c "$WORK/touch.c" -o "$WORK/touch.o" || exit 2

accepted=0; rejected=0; missed=0; bad=0
for ((seed = FIRST; seed < FIRST + COUNT; seed++)); do
    src="$WORK/$seed.c"
    python3 "$HERE/own_gen.py" "$seed" > "$src" || exit 2
    "${CC_RUST:-$ROOT/cc_rust}" "$src" -S --no-color -o "$WORK/$seed.s" 2> "$WORK/$seed.err"
    rc=$?
    if [ $rc -eq 1 ] && grep -q '^error: aborting due to' "$WORK/$seed.err"; then
        rejected=$((rejected + 1))
    elif [ $rc -ne 0 ]; then
        echo "FAIL: own seed $seed: the compiler exited with $rc"; bad=$((bad + 1)); continue
    elif gcc -fsanitize=address "$WORK/$seed.s" "$WORK/touch.o" -o "$WORK/$seed.bin" 2> "$WORK/$seed.err" &&
         timeout 10 "$WORK/$seed.bin" > /dev/null 2> "$WORK/$seed.err"; then
        accepted=$((accepted + 1))
    elif gcc -w -fsanitize=address "$src" "$WORK/touch.o" -o "$WORK/$seed.gcc" 2>> "$WORK/$seed.err" &&
         ! timeout 10 "$WORK/$seed.gcc" > /dev/null 2>&1; then
        missed=$((missed + 1))   # Wrong with gcc as well
        if [ -n "$KEEP_MISSED" ]; then continue; fi
    else
        echo "FAIL: own seed $seed: $(grep -m1 'ERROR\|error' "$WORK/$seed.err" | cut -c1-120)"; bad=$((bad + 1)); continue
    fi
    rm -f "$WORK/$seed".*
done
echo "  own seeds $FIRST..$((FIRST + COUNT - 1)) -> $accepted run cleanly, $rejected rejected, $missed wrong but accepted, $bad broken"
[ $bad -eq 0 ]
