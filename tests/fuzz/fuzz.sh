#!/usr/bin/env bash
# Random differential testing: generate programs with gen.py, keep the ones gcc's
# UBSan finds well-defined, and require cc_rust's output to match gcc's.
#
# Usage: tests/fuzz/fuzz.sh FIRST_SEED COUNT
#   Same seeds always produce the same programs, so failures are reproducible:
#   python3 tests/fuzz/gen.py SEED > prog.c
# GEN=init_gen.py picks the generator of initializers instead.
#
# A mismatching program is kept as build/fuzz/fail_SEED.c.
set -u

first=${1:?usage: fuzz.sh FIRST_SEED COUNT}
count=${2:?usage: fuzz.sh FIRST_SEED COUNT}
here=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-build/fuzz}
GCC=${GCC:-gcc}
GEN=${GEN:-gen.py}
mkdir -p "$WORK"

compared=0
skipped=0
failed=0

for ((seed = first; seed < first + count; seed++)); do
    src="$WORK/fuzz_$seed.c"
    python3 -I "$here/$GEN" "$seed" > "$src"

    # Screen out undefined behavior so that only well-defined programs are compared.
    # Programs exit with a checksum in 0..127, so UBSan reports with exit code 200.
    if ! "$GCC" -std=c11 -O0 -w -fsanitize=undefined,float-cast-overflow \
            -fno-sanitize-recover=all "$src" -o "$WORK/ubsan_$seed" 2> "$WORK/gen_err.txt"; then
        echo "FAIL: seed $seed: $GEN produced a program gcc rejects (a generator bug):"
        sed 's/^/    /' "$WORK/gen_err.txt" | head -10
        failed=$((failed + 1))
        continue
    fi
    UBSAN_OPTIONS=exitcode=200 timeout 10 "$WORK/ubsan_$seed" > /dev/null 2>&1
    status=$?
    if [ "$status" -eq 200 ] || [ "$status" -eq 124 ]; then
        skipped=$((skipped + 1))
        rm -f "$src" "$WORK/ubsan_$seed"
        continue
    fi
    rm -f "$WORK/ubsan_$seed"

    if WORK="$WORK/run" "$here/../difftest.sh" "$src" > "$WORK/result.txt"; then
        compared=$((compared + 1))
        rm -f "$src"
    else
        failed=$((failed + 1))
        cp "$src" "$WORK/fail_$seed.c"
        echo "FAIL: seed $seed (program kept at $WORK/fail_$seed.c)"
        sed 's/^/    /' "$WORK/result.txt" | head -20
    fi
done

echo "  fuzz ($GEN) seeds $first..$((first + count - 1)) -> $compared match gcc, $skipped skipped (UB), $failed differ"
[ "$failed" -eq 0 ]
