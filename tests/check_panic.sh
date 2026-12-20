#!/bin/sh
# Usage: check_panic.sh <cc_rust> <build_dir> <test_name> <expected message>
# Compiles tests/<test_name>.c, runs it, and checks for a Rust-style panic:
# exit status 101 and "thread 'main' panicked at tests/<test_name>.c:LINE:COL:".
cc="$1"; out="$2"; name="$3"; msg="$4"

"$cc" "tests/$name.c" --no-color -o "$out/$name" || exit 1
"./$out/$name" > /dev/null 2> "$out/$name.err"
rc=$?
if [ "$rc" -ne 101 ]; then
    echo "FAIL: $name exited with $rc, expected 101"; exit 1
fi
grep -q "thread 'main' panicked at tests/$name.c:" "$out/$name.err" || {
    echo "FAIL: $name: missing panic location"; cat "$out/$name.err"; exit 1; }
grep -qF "$msg" "$out/$name.err" || {
    echo "FAIL: $name: expected \"$msg\""; cat "$out/$name.err"; exit 1; }
echo "  $name -> panicked (exit 101): $msg"
