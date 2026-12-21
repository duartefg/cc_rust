#!/usr/bin/env bash
# Compiles programs that include the system's libc headers, preprocessed by gcc
# (`gcc -E -P`), and checks them against gcc with tests/difftest.sh.
#
# Usage: tests/headers.sh FILE.c...
set -u

GCC=${GCC:-gcc}
WORK=${WORK:-build/headers}
mkdir -p "$WORK"

pre=()
for src in "$@"; do
    out="$WORK/$(basename "$src" .c).c"
    if ! "$GCC" -std=c11 -E -P "$src" -o "$out"; then
        echo "FAIL: $src: gcc could not preprocess it"
        exit 1
    fi
    pre+=("$out")
done
WORK="$WORK/diff" "$(dirname "$0")/difftest.sh" "${pre[@]}"
