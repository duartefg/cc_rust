#!/usr/bin/env bash
# Differential testing: compile each C program with cc_rust and with gcc, run both,
# and require identical stdout and exit status.
#
# Usage: tests/difftest.sh [-k] FILE.c...
#   -k  keep going after a mismatch (default: stop at the first one)
#
# Environment: CC_RUST (default ./cc_rust), GCC (default gcc), WORK (default build/difftest),
#              TIMEOUT seconds per run (default 10)
set -u

CC_RUST=${CC_RUST:-./cc_rust}
GCC=${GCC:-gcc}
WORK=${WORK:-build/difftest}
TIMEOUT=${TIMEOUT:-10}

keep_going=0
if [ "${1:-}" = "-k" ]; then
    keep_going=1
    shift
fi

mkdir -p "$WORK"
pass=0
fail=0

for src in "$@"; do
    name=$(basename "$src" .c)
    ours="$WORK/$name.cc_rust"
    ref="$WORK/$name.gcc"
    problem=""

    # gcc is the reference; it must accept the program
    if ! "$GCC" -std=c11 -O0 -w "$src" -o "$ref" -lm 2> "$WORK/$name.gcc.err"; then
        problem="gcc failed to compile it (the test program is invalid):\n$(cat "$WORK/$name.gcc.err")"
    elif ! "$CC_RUST" "$src" --no-color -o "$ours" 2> "$WORK/$name.cc_rust.err"; then
        problem="cc_rust failed to compile it:\n$(cat "$WORK/$name.cc_rust.err")"
    else
        timeout "$TIMEOUT" "$ref" > "$WORK/$name.gcc.out" 2>&1
        ref_status=$?
        timeout "$TIMEOUT" "$ours" > "$WORK/$name.cc_rust.out" 2>&1
        our_status=$?
        if [ "$ref_status" -eq 124 ]; then
            problem="the gcc build timed out after ${TIMEOUT}s"
        elif ! diff -q "$WORK/$name.gcc.out" "$WORK/$name.cc_rust.out" > /dev/null; then
            problem="output differs (< gcc, > cc_rust):\n$(diff "$WORK/$name.gcc.out" "$WORK/$name.cc_rust.out" | head -20)"
        elif [ "$ref_status" -ne "$our_status" ]; then
            problem="exit status differs: gcc $ref_status, cc_rust $our_status"
        fi
    fi

    if [ -z "$problem" ]; then
        pass=$((pass + 1))
        echo "  diff/$name -> matches gcc"
    else
        fail=$((fail + 1))
        echo "FAIL: $src: $(printf '%b' "$problem")"
        [ "$keep_going" -eq 1 ] || exit 1
    fi
done

if [ "$fail" -ne 0 ]; then
    echo "difftest: $fail of $((pass + fail)) program(s) differ from gcc"
    exit 1
fi
