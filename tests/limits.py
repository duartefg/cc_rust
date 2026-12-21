#!/usr/bin/env python3
"""Programs larger than any fixed-size table the compiler once had.

Each case is compiled by cc_rust and by gcc and must exit with the same status, so
code that the compiler silently dropped or miscompiled shows up as a mismatch.
The two depth limits that remain must be reported as errors.

usage: limits.py CC_RUST BUILD_DIR
"""
import os
import subprocess
import sys

CC, OUT = sys.argv[1], sys.argv[2]
os.makedirs(OUT, exist_ok=True)


def long_block():
    body = "\n".join("    x = x + %d;" % (i % 7) for i in range(600))
    return "int main() {\n    int x = 0;\n%s\n    return x %% 251;\n}\n" % body


def many_functions():
    fns = "\n".join("int f%d() { return %d; }" % (i, i % 5) for i in range(400))
    calls = " + ".join("f%d()" % i for i in range(0, 400, 7))
    return "%s\nint main() { return (%s) %% 251; }\n" % (fns, calls)


def many_fields():
    fields = "\n".join("    int f%d;" % i for i in range(150))
    sets = "\n".join("    s.f%d = %d;" % (i, i) for i in range(150))
    return ("struct Big {\n%s\n};\nint main() {\n    struct Big s;\n%s\n"
            "    return (s.f0 + s.f75 + s.f149) %% 251;\n}\n" % (fields, sets))


def many_structs():
    defs = "\n".join("struct S%d { int v; };" % i for i in range(120))
    return ("%s\nint main() {\n    struct S0 a;\n    struct S119 b;\n"
            "    a.v = 3;\n    b.v = 39;\n    return a.v + b.v;\n}\n" % defs)


def many_params():
    n = 60
    params = ", ".join("int a%d" % i for i in range(n))
    args = ", ".join(str(i) for i in range(n))
    return ("int pick(%s) { return a0 + a33 + a59; }\n"
            "int main() { return pick(%s); }\n" % (params, args))


def many_cases():
    arms = "\n".join("        case %d: r = %d; break;" % (i, (i * 3) % 200) for i in range(200))
    return ("int f(int x) {\n    int r = -1;\n    switch (x) {\n%s\n"
            "        default: r = 7;\n    }\n    return r;\n}\n"
            "int main() { return (f(0) + f(99) + f(199) + f(500)) %% 251; }\n" % arms)


def long_case_arm():
    stmts = "\n".join("            r = r + 1;" for _ in range(300))
    return ("int main() {\n    int r = 0;\n    switch (r) {\n        case 0:\n%s\n"
            "            break;\n    }\n    return r %% 251;\n}\n" % stmts)


def many_locals():
    # Each local is freed automatically at the end of the scope
    decls = "\n".join("        int *p%d = malloc(4);\n        if (!p%d) return 1;\n"
                      "        *p%d = %d;\n        s = s + *p%d;" % (i, i, i, i % 3, i)
                      for i in range(300))
    return ("void *malloc(int size);\nint main() {\n    int s = 0;\n    {\n%s\n    }\n"
            "    return s %% 251;\n}\n" % decls)


def deep_loops():
    # 100 nested loops; each `break` must leave only its own loop, so n counts every level
    code = "n = n + 1;\nbreak;\n"
    for _ in range(99):
        code = "while (1) {\n%s}\nn = n + 1;\nbreak;\n" % code
    return "int main() {\n    int n = 0;\nwhile (1) {\n%s}\n    return n;\n}\n" % code


def many_typedefs():
    defs = "\n".join("typedef int T%d;" % i for i in range(300))
    return "%s\nint main() { T0 a = 2; T299 b = 40; return a + b; }\n" % defs


def big_macro_arg():
    expr = " + ".join("1" for _ in range(600))   # ~1200 tokens; the old limit was 64
    return "#define ID(x) x\nint main() { return ID(%s) %% 251; }\n" % expr


def many_macro_params():
    n = 50
    params = ", ".join("p%d" % i for i in range(n))
    args = ", ".join(str(i) for i in range(n))
    return ("#define PICK(%s) (p0 + p40 + p49)\n"
            "int main() { return PICK(%s); }\n" % (params, args))


def long_macro_body():
    body = " + ".join("1" for _ in range(600))   # ~1200 tokens; the old limit was 512
    return "#define MANY (%s)\nint main() { return MANY %% 251; }\n" % body


def deep_ifdef():
    depth = 150
    opens = "".join("#ifndef NOPE%d\n" % i for i in range(depth))
    closes = "#endif\n" * depth
    return "%sint main() { return 42; }\n%s" % (opens, closes)


def nested_macros():
    # 150 macros, each expanding to the next: deep, but within the input stack
    defs = "\n".join("#define M%d (M%d + 1)" % (i, i + 1) for i in range(150))
    return "%s\n#define M150 0\nint main() { return M0 %% 251; }\n" % defs


# Deep nesting, just under PARSER_MAX_NESTING (10000): the parser and every later pass
# recurse once per level, so these need the compiler's large stack
DEEP = 9900


def deep_chain():
    # Parsed by a loop, but builds a tree DEEP levels tall
    return "int main() { return (%s) %% 251; }\n" % " + ".join("1" for _ in range(DEEP))


def deep_parens():
    return "int main() { return %s1%s; }\n" % ("(" * DEEP, ")" * DEEP)


def deep_blocks():
    return "int main() {\n    int x = 0;\n%sx = 1;%s\n    return x;\n}\n" % ("{" * DEEP, "}" * DEEP)


def deep_ifs():
    return "int main() {\n    int x = 0;\n%sx = 5;\n    return x;\n}\n" % ("if (1) " * DEEP)


def deep_assign():
    return "int main() {\n    int a;\n    %s3;\n    return a;\n}\n" % ("a = " * DEEP)


def deep_do():
    n = 100
    return ("int main() {\n    int x = 0;\n%s x++; %s\n    return x;\n}\n"
            % ("do { " * n, "} while (x < 0); " * n))


def deep_comma():
    return "int main() {\n    int x = 0;\n    return (%s);\n}\n" % ", ".join("x++" for _ in range(DEEP))


CASES = [
    ("long_block", long_block),
    ("many_functions", many_functions),
    ("many_fields", many_fields),
    ("many_structs", many_structs),
    ("many_params", many_params),
    ("many_cases", many_cases),
    ("long_case_arm", long_case_arm),
    ("many_locals", many_locals),
    ("deep_loops", deep_loops),
    ("many_typedefs", many_typedefs),
    ("big_macro_arg", big_macro_arg),
    ("many_macro_params", many_macro_params),
    ("long_macro_body", long_macro_body),
    ("deep_ifdef", deep_ifdef),
    ("nested_macros", nested_macros),
    ("deep_chain", deep_chain),
    ("deep_parens", deep_parens),
    ("deep_blocks", deep_blocks),
    ("deep_ifs", deep_ifs),
    ("deep_assign", deep_assign),
    ("deep_do", deep_do),
    ("deep_comma", deep_comma),
]


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=60)


failed = 0
for name, make in CASES:
    src = os.path.join(OUT, "limit_%s.c" % name)
    with open(src, "w") as f:
        f.write(make())
    ours, ref = os.path.join(OUT, "limit_%s" % name), os.path.join(OUT, "limit_%s_gcc" % name)
    c = run([CC, src, "--no-color", "-o", ours])
    g = run(["gcc", "-w", "-x", "c", src, "-o", ref])
    if c.returncode != 0 or g.returncode != 0:
        print("FAIL: limits/%s did not compile:\n%s%s" % (name, c.stderr[-2000:], g.stderr[-2000:]))
        failed += 1
        continue
    got, want = run([ours]).returncode, run([ref]).returncode
    status = "exit %d, same as gcc" % got if got == want else "exit %d, gcc exits %d" % (got, want)
    print("  limits/%s -> %s" % (name, status))
    failed += got != want


# Depth limits that stay must be reported, not overflowed or ignored
def expect_error(name, files, main, message):
    global failed
    for fname, text in files.items():
        with open(os.path.join(OUT, fname), "w") as f:
            f.write(text)
    c = run([CC, os.path.join(OUT, main), "--no-color", "-o", os.path.join(OUT, "limit_err")])
    errors = c.stderr.count("\nerror: ") + c.stderr.startswith("error: ")
    # The error itself plus "aborting due to 1 previous error(s)": no cascade of follow-ups
    ok = c.returncode == 1 and ("error: " + message) in c.stderr and errors == 2
    print("  limits/%s -> %s" % (name, "rejected: " + message if ok else "FAIL:\n" + c.stderr[-2000:]))
    failed += not ok


expect_error("include_recursion",
             {"limit_self.h": '#include "limit_self.h"\nint f(void);\n',
              "limit_include.c": '#include "limit_self.h"\nint main() { return 0; }\n'},
             "limit_include.c", "`#include` nested too deeply (is a header including itself?)")
expect_error("macro_nesting",
             {"limit_macros.c": "\n".join("#define N%d (N%d + 1)" % (i, i + 1) for i in range(400))
                                + "\n#define N400 0\nint main() { return N0; }\n"},
             "limit_macros.c", "macro expansion nested too deeply")

TOO_DEEP = "code is nested too deeply (the limit is 10000 levels)"
over = 10100
expect_error("too_deep_chain",
             {"limit_too_deep_chain.c": "int main() { return %s; }\n" % " + ".join("1" for _ in range(over))},
             "limit_too_deep_chain.c", TOO_DEEP)
expect_error("too_deep_parens",
             {"limit_too_deep_parens.c": "int main() { return %s1%s; }\n" % ("(" * 200000, ")" * 200000)},
             "limit_too_deep_parens.c", TOO_DEEP)
expect_error("too_deep_blocks",
             {"limit_too_deep_blocks.c": "int main() { %s%s return 0; }\n" % ("{" * over, "}" * over)},
             "limit_too_deep_blocks.c", TOO_DEEP)
expect_error("too_deep_pointer",
             {"limit_too_deep_ptr.c": "int main() { int %sp = 0; return 0; }\n" % ("*" * over)},
             "limit_too_deep_ptr.c", TOO_DEEP)

sys.exit(1 if failed else 0)
