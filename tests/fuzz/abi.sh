#!/usr/bin/env bash
# Checks struct passing against gcc: for each seed, tests/fuzz/abi_gen.py writes a caller
# and a callee, and every pairing of cc_rust and gcc must print what gcc alone does.
#
# Usage: tests/fuzz/abi.sh FIRST_SEED COUNT
#
# Environment: CC_RUST (default ./cc_rust), GCC (default gcc), WORK (default build/abi)
set -u

CC_RUST=${CC_RUST:-./cc_rust}
GCC=${GCC:-gcc}
WORK=${WORK:-build/abi}
first=$1
count=$2
here=$(dirname "$0")

for ((seed = first; seed < first + count; seed++)); do
    dir="$WORK/$seed"
    rm -rf "$dir"
    mkdir -p "$dir"
    fail() { echo "FAIL: ABI seed $seed ($dir): $1"; exit 1; }

    python3 "$here/abi_gen.py" "$seed" "$dir" || fail "the generator failed"
    "$GCC" -w -Wno-psabi -O1 -c "$dir/support.c" -o "$dir/support.o" || fail "gcc rejected support.c"
    for part in caller callee; do
        "$GCC" -w -Wno-psabi -O2 -c "$dir/$part.c" -o "$dir/$part.gcc.o" || fail "gcc rejected $part.c"
        # The safety checker is not under test, and `fill` hides initialization from it
        "$CC_RUST" "$dir/$part.c" -S --no-safety --no-color -o "$dir/$part.s" || fail "cc_rust rejected $part.c"
        "$GCC" -c "$dir/$part.s" -o "$dir/$part.ours.o" || fail "$part.s does not assemble"
    done
    for pair in gcc.gcc ours.gcc gcc.ours ours.ours; do
        "$GCC" "$dir/caller.${pair%.*}.o" "$dir/callee.${pair#*.}.o" "$dir/support.o" -o "$dir/$pair" ||
            fail "$pair does not link"
        timeout 10 "$dir/$pair" > "$dir/$pair.out" 2>&1 || fail "caller.callee $pair crashed"
        cmp -s "$dir/gcc.gcc.out" "$dir/$pair.out" || fail "caller.callee $pair differs from gcc"
    done
    rm -rf "$dir"
done
echo "  abi seeds $first..$((first + count - 1)) -> structs by value interoperate with gcc both ways"
