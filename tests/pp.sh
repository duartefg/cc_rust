#!/usr/bin/env bash
# Compares `cc_rust -E` with `gcc -E -P` token for token: whitespace is removed from
# both before comparing, since the two space and break lines differently.
#
# Usage: tests/pp.sh FILE.c...
set -u

CC_RUST=${CC_RUST:-./cc_rust}
GCC=${GCC:-gcc}
WORK=${WORK:-build/pp}
mkdir -p "$WORK"

status=0
for src in "$@"; do
    name=$(basename "$src" .c)
    if ! "$GCC" -std=c11 -E -P "$src" -o "$WORK/$name.gcc.i" 2> "$WORK/$name.gcc.err"; then
        echo "FAIL: $src: gcc could not preprocess it:"; cat "$WORK/$name.gcc.err"
        status=1; continue
    fi
    if ! "$CC_RUST" -E "$src" --no-color > "$WORK/$name.cc_rust.i" 2> "$WORK/$name.cc_rust.err"; then
        echo "FAIL: $src: cc_rust could not preprocess it:"; cat "$WORK/$name.cc_rust.err"
        status=1; continue
    fi
    # The token streams, without whitespace or line breaks (gcc keeps the line breaks
    # inside a macro call's arguments; cc_rust puts the expansion on one line)
    for f in gcc cc_rust; do
        tr -d ' \t\n' < "$WORK/$name.$f.i" > "$WORK/$name.$f.tokens"
    done
    if cmp -s "$WORK/$name.gcc.tokens" "$WORK/$name.cc_rust.tokens"; then
        echo "  pp/$name -> same tokens as gcc -E"
    else
        echo "FAIL: $src: expansion differs (< gcc, > cc_rust, whitespace removed):"
        for f in gcc cc_rust; do tr -d ' \t' < "$WORK/$name.$f.i" | grep -v '^$' > "$WORK/$name.$f.lines"; done
        diff "$WORK/$name.gcc.lines" "$WORK/$name.cc_rust.lines" | head -20
        status=1
    fi
done
exit $status
