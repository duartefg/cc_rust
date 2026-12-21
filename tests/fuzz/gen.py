#!/usr/bin/env python3
"""Generate a random C program in the subset cc_rust supports, for differential testing.

Usage: gen.py SEED

The same seed always yields the same program. Programs may still contain undefined
behavior (e.g. signed overflow); tests/fuzz/fuzz.sh screens them with gcc's UBSan and
skips any that trip it, so only well-defined programs are compared against gcc.

Everything printed is deterministic: ints with %d, doubles with %.17g, the other
integer types with their own formats, and the exit status is a checksum of the final
state.
"""
import random
import sys

INT_BIN_OPS = ["+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"]
CMP_OPS = ["<", "<=", ">", ">=", "==", "!="]
DBL_BIN_OPS = ["+", "-", "*", "/"]

# The other integer types: (C type, variable name, printf format). Mixing them exercises
# the integer promotions, the usual arithmetic conversions and unsigned wraparound.
WIDE_TYPES = [
    ("unsigned", "wu", "%u"),
    ("long", "wl", "%ld"),
    ("unsigned long", "wul", "%lu"),
    ("short", "ws", "%d"),
    ("unsigned short", "wus", "%d"),
    ("unsigned char", "wuc", "%d"),
    ("long long", "wll", "%lld"),
    ("_Bool", "wb", "%d"),
]
INT_TYPE_NAMES = ["int", "char"] + [t for t, _, _ in WIDE_TYPES]
WIDE_LITERALS = [
    "0u", "1u", "7u", "4294967295u", "0xFFFFFFFF", "0x80000000", "2147483648", "-1",
    "3000000000L", "-5000000000L", "18446744073709551615UL", "0x8000000000000000",
    "255", "65535", "-32768", "40000", "(unsigned char)-1", "(short)40000", "'\\xff'",
]


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.lines = []
        self.indent = 1
        self.funcs = []  # (name, return_kind, [param kinds])

    def emit(self, text):
        self.lines.append("    " * self.indent + text)

    # ---- expressions -------------------------------------------------------
    def int_leaf(self, ints):
        if self.r.random() < 0.35:
            return str(self.r.randint(-50, 300))
        return self.r.choice(ints)

    def int_expr(self, ints, dbls, depth):
        r = self.r
        if depth <= 0 or r.random() < 0.25:
            return self.int_leaf(ints)
        k = r.random()
        if k < 0.55:
            op = r.choice(INT_BIN_OPS)
            a = self.int_expr(ints, dbls, depth - 1)
            b = self.int_expr(ints, dbls, depth - 1)
            if op in ("/", "%"):
                # Keep divisors nonzero: (b & 15) + 1 is in 1..16
                return f"({a} {op} (({b} & 15) + 1))"
            if op in ("<<", ">>"):
                return f"(({a} & 1023) {op} ({b} & 7))"
            return f"({a} {op} {b})"
        if k < 0.68:
            return f"({self.int_expr(ints, dbls, depth - 1)} {r.choice(CMP_OPS)} {self.int_expr(ints, dbls, depth - 1)})"
        if k < 0.76:
            return f"({self.dbl_expr(ints, dbls, depth - 1)} {r.choice(CMP_OPS)} {self.dbl_expr(ints, dbls, depth - 1)})"
        if k < 0.84:
            op = r.choice(["&&", "||"])
            return f"({self.int_expr(ints, dbls, depth - 1)} {op} {self.int_expr(ints, dbls, depth - 1)})"
        if k < 0.92:
            if r.random() < 0.25:   # The left side is evaluated, but its value is not used
                return f"({self.int_expr(ints, dbls, depth - 1)}, {self.int_expr(ints, dbls, depth - 1)})"
            op = r.choice(["-", "!", "~"])
            return f"({op}({self.int_expr(ints, dbls, depth - 1)}))"
        # Call a helper that returns int
        cands = [f for f in self.funcs if f[1] == "int"]
        if cands:
            return self.call(r.choice(cands), ints, dbls, depth - 1)
        return self.int_leaf(ints)

    def dbl_leaf(self, dbls):
        if self.r.random() < 0.35:
            return self.r.choice(["0.5", "1.25", "-2.75", "3.0", "10.0", "0.1", "100.5", "-0.125"])
        return self.r.choice(dbls)

    def dbl_expr(self, ints, dbls, depth):
        r = self.r
        if depth <= 0 or r.random() < 0.25:
            return self.dbl_leaf(dbls)
        k = r.random()
        if k < 0.6:
            op = r.choice(DBL_BIN_OPS)
            return f"({self.dbl_expr(ints, dbls, depth - 1)} {op} {self.dbl_expr(ints, dbls, depth - 1)})"
        if k < 0.75:
            # Mixed int/double arithmetic exercises implicit conversions
            return f"({self.int_expr(ints, dbls, depth - 1)} {r.choice(DBL_BIN_OPS)} {self.dbl_expr(ints, dbls, depth - 1)})"
        if k < 0.85:
            return f"(-({self.dbl_expr(ints, dbls, depth - 1)}))"
        cands = [f for f in self.funcs if f[1] == "double"]
        if cands:
            return self.call(r.choice(cands), ints, dbls, depth - 1)
        return self.dbl_leaf(dbls)

    def call(self, fn, ints, dbls, depth):
        name, ret, params = fn
        if self.r.random() < 0.3:   # Through a function pointer
            name = f"(({ret} (*)({', '.join(params)})){name})"
        args = [self.int_expr(ints, dbls, min(depth, 1)) if p == "int" else
                self.dbl_expr(ints, dbls, min(depth, 1)) for p in params]
        return f"{name}({', '.join(args)})"

    def cond(self, ints, dbls):
        if self.r.random() < 0.7:
            return self.int_expr(ints, dbls, 2)
        return f"({self.dbl_expr(ints, dbls, 2)} {self.r.choice(CMP_OPS)} {self.dbl_expr(ints, dbls, 2)})"

    # ---- other integer types -----------------------------------------------
    def wide_leaf(self, ints):
        r = self.r
        if r.random() < 0.35:
            return r.choice(WIDE_LITERALS)
        return r.choice(ints + [n for _, n, _ in WIDE_TYPES])

    def wide_expr(self, ints, dbls, depth):
        r = self.r
        if depth <= 0 or r.random() < 0.25:
            return self.wide_leaf(ints)
        sub = lambda: self.wide_expr(ints, dbls, depth - 1)
        k = r.random()
        if k < 0.45:
            op = r.choice(["+", "-", "*", "/", "%", "&", "|", "^"])
            if op in ("/", "%"):
                return f"({sub()} {op} (({sub()} & 15) + 1))"
            return f"({sub()} {op} {sub()})"
        if k < 0.55:
            # Left shifts of negative values are undefined: shift an unsigned value
            ty, width = r.choice([("unsigned", 31), ("unsigned long", 63)])
            return f"(({ty})({sub()}) << ({sub()} & {width}))"
        if k < 0.62:
            return f"({sub()} >> ({sub()} & 31))"
        if k < 0.72:
            return f"({sub()} {r.choice(CMP_OPS)} {sub()})"
        if k < 0.80:
            return f"(({r.choice(INT_TYPE_NAMES)})({sub()}))"
        if k < 0.88:
            return f"({r.choice(['-', '~', '!'])}({sub()}))"
        # Integer to double conversions, compared so the result stays an integer
        return f"({sub()} {r.choice(CMP_OPS)} {self.dbl_expr(ints, dbls, 1)})"

    def wide_stmt(self, ints, dbls):
        r = self.r
        _, w, _ = r.choice(WIDE_TYPES)
        k = r.random()
        if k < 0.35:
            self.emit(f"{w} = {self.wide_expr(ints, dbls, 3)};")
        elif k < 0.55:
            op = r.choice(["+=", "-=", "*=", "&=", "|=", "^="])
            self.emit(f"{w} {op} {self.wide_leaf(ints)};")
        elif k < 0.62:
            self.emit(f"{w} {r.choice(['/=', '%='])} ({self.wide_leaf(ints)} & 15) + 1;")
        elif k < 0.68:
            self.emit(f"{w} >>= {self.wide_leaf(ints)} & 7;")
        elif k < 0.74:
            v = r.choice(ints)
            self.emit(f"{v} = (int)({self.step(w)} % 1000);")
        elif k < 0.87:
            v = r.choice(ints)
            self.emit(f"{v} = (int)(({self.wide_expr(ints, dbls, 2)}) % 30011);")
        else:
            d = r.choice(dbls)
            self.emit(f"{d} = {d} * 0.5 + {w};")

    def step(self, v):
        """`v++`, `--v` and so on: the value is the one before or after"""
        op = self.r.choice(["++", "--"])
        return f"({v}{op})" if self.r.random() < 0.5 else f"({op}{v})"

    # ---- helper functions --------------------------------------------------
    def gen_helper(self, idx):
        r = self.r
        ret = r.choice(["int", "double"])
        nparams = r.randint(1, 10)  # up to 10 so some land on the stack
        params = [r.choice(["int", "double"]) for _ in range(nparams)]
        names = [f"p{i}" for i in range(nparams)]
        ints = [n for n, k in zip(names, params) if k == "int"] or ["1"]
        dbls = [n for n, k in zip(names, params) if k == "double"] or ["1.0"]
        sig = ", ".join(f"{k} {n}" for n, k in zip(names, params))
        name = f"f{idx}"
        out = [f"{ret} {name}({sig}) {{"]
        # Keeps its value between calls. Only a sum that comes out the same in any order may
        # depend on it: C does not say which call in `f(1) + f(2)` is made first.
        out.append(f"    static int calls = {r.randint(-5, 5)};")
        out.append(f"    tally += (unsigned){r.choice(['++calls', 'calls++'])} * {r.randint(1, 99)}u;")
        out.append(f"    int acc = {self.int_expr(ints, dbls, 2)};")
        out.append(f"    double dacc = {self.dbl_expr(ints, dbls, 2)};")
        out.append(f"    for (int i = 0; i < {r.randint(1, 6)}; i++) {{")
        out.append(f"        acc = (acc * 31 + {self.int_expr(ints + ['i'], dbls, 1)}) % 10007;")
        out.append(f"        dacc = dacc * 0.5 + {self.dbl_expr(ints + ['i'], dbls, 1)};")
        out.append("    }")
        out.append(f"    if ({self.cond(ints + ['acc'], dbls + ['dacc'])}) {{")
        out.append("        acc = acc + 1, tally++;")
        out.append("    }")
        if ret == "int":
            out.append("    return acc;")
        else:
            out.append("    return dacc + acc;")
        out.append("}")
        self.funcs.append((name, ret, params))
        return out

    # ---- main body statements ----------------------------------------------
    def stmt(self, ints, dbls, depth):
        r = self.r
        if r.random() < 0.2:
            self.wide_stmt(ints, dbls)
            return
        k = r.random()
        if k < 0.25:
            v = r.choice(ints)
            self.emit(f"{v} = ({self.int_expr(ints, dbls, 3)}) % 30011;")
        elif k < 0.38:
            v = r.choice(dbls)
            self.emit(f"{v} = {self.dbl_expr(ints, dbls, 3)};")
        elif k < 0.50:
            v = r.choice(ints)
            op = r.choice(["+=", "-=", "*=", "&=", "|=", "^="])
            self.emit(f"{v} {op} {self.int_leaf(ints)};")
            self.emit(f"{v} = {v} % 30011;")
        elif k < 0.56:
            v = r.choice(ints)
            op = r.choice(["/=", "%="])
            self.emit(f"{v} {op} ({self.int_leaf(ints)} & 7) + 1;")
        elif k < 0.62:
            v = r.choice(dbls)
            self.emit(f"{v} {r.choice(['+=', '-=', '*=', '/='])} {self.dbl_leaf(dbls)};")
        elif k < 0.67:
            v = r.choice(ints)
            step = self.step(v)
            others = [n for n in ints if n != v]
            how = r.randint(0, 3) if others else 0
            if how == 0:
                self.emit(f"{step};")
            elif how == 1:   # The value is the one before the step
                self.emit(f"{r.choice(others)} = ({step} + {self.int_leaf(others)}) % 30011;")
            elif how == 2:
                self.emit(f"arr[{step} & 7] = {self.int_leaf(others)} % 30011;")
            else:
                self.emit(f"if ({step} {r.choice(CMP_OPS)} {self.int_leaf(others)}) {{ {r.choice(others)} = {step} % 30011; }}")
        elif k < 0.72:
            self.emit(f"arr[{r.choice(ints)} & 7] = {self.int_expr(ints, dbls, 2)} % 30011;")
            self.emit(f"{r.choice(ints)} = arr[{self.int_expr(ints, dbls, 1)} & 7];")
        elif k < 0.77:
            # Borrows end at their last use, so each pointer lives in its own block
            # and the borrowed variable is only touched through it meanwhile.
            v, w = r.sample(ints, 2)
            self.emit("{")
            self.emit("    struct State *ps = &s;")
            self.emit(f"    ps->inner.x = {self.int_expr(ints, dbls, 2)} % 30011;")
            self.emit(f"    ps->d = ps->d * 0.5 + {self.dbl_expr(ints, dbls, 1)};")
            self.emit("}")
            self.emit("{")
            self.emit(f"    int *pi = &{v};")
            self.emit(f"    *pi = *pi + s.inner.x % 100;")
            self.emit("}")
            self.emit("{")
            self.emit(f"    const int *cp = &{v};")
            self.emit(f"    {w} = (*cp + {v}) % 30011;")  # Reading during a shared borrow is fine
            self.emit("}")
        elif k < 0.785:
            v = r.choice(ints)
            self.emit("{")
            self.emit(f"    int *lo = &arr[{self.int_leaf(ints)} & 7], *hi = arr + ({self.int_leaf(ints)} & 7);")
            self.emit(f"    {v} = (int)(hi - lo) * 3 + (lo {r.choice(CMP_OPS)} hi);")
            self.emit(f"    if (lo {r.choice(['<', '<='])} hi) {{ hi -= (hi - lo) / 2; *hi = {v}; }}")
            self.emit(f"    {v} += (int)((char *)hi - (char *)arr);")
            self.emit("}")
        elif k < 0.792:
            v, w = r.choice(ints), r.choice(ints)
            self.emit("{")
            self.emit(f"    int near = {v}, row[3] = {{ {w}, 1 }};")
            self.emit(f"    kept = {r.choice(['&near', 'row', 'row + 1', '&row[2]', 'same(row)'])};")
            self.emit("    int *got = kept;")
            self.emit(f"    if (got) {{ *got += 3; {w} = (near + row[0] + row[1] + row[2]) % 30011; }}")
            self.emit("    kept = 0;")  # A global must not keep the address any longer
            self.emit("}")
        elif k < 0.80:
            self.emit(f"c = {self.int_expr(ints, dbls, 2)};")
            self.emit(f"{r.choice(ints)} += c;")
        elif depth > 0 and k < 0.87:
            self.emit(f"if ({self.cond(ints, dbls)}) {{")
            self.block(ints, dbls, depth - 1)
            if r.random() < 0.5:
                self.emit("} else {")
                self.block(ints, dbls, depth - 1)
            self.emit("}")
        elif depth > 0 and k < 0.93:
            lv = f"k{len(self.lines)}"
            if r.random() < 0.35:
                self.emit(f"int {lv} = {r.randint(0, 3)};")
                self.emit("do {")
                self.block([n for n in ints if n != lv], dbls, depth - 1)
                if r.random() < 0.3:
                    self.emit(f"    if ({self.cond(ints, dbls)}) {r.choice(['break', 'continue'])};")
                tail = r.choice([f"++{lv} < 4", f"{lv}++ < 3", f"{lv} += 2, {lv} < 5", "0"])
                self.emit(f"}} while ({tail});")
                return
            self.emit(f"for (int {lv} = 0; {lv} < {r.randint(1, 5)}; {r.choice([lv + '++', '++' + lv])}) {{")
            self.block(ints + [lv], dbls, depth - 1)
            self.emit("}")
        elif depth > 0:
            self.emit(f"switch ({r.choice(ints)} & 3) {{")
            for case in range(r.randint(1, 3)):
                self.emit(f"    case {case}:")
                self.indent += 1
                self.stmt(ints, dbls, 0)
                if r.random() < 0.7:
                    self.emit("    break;")
                self.indent -= 1
            self.emit("    default:")
            self.indent += 1
            self.stmt(ints, dbls, 0)
            self.indent -= 1
            self.emit("}")
        else:
            v = r.choice(ints)
            self.emit(f"{v} = ({self.int_expr(ints, dbls, 2)}) % 30011;")

    def block(self, ints, dbls, depth):
        self.indent += 1
        for _ in range(self.r.randint(1, 3)):
            self.stmt(ints, dbls, depth)
        self.indent -= 1

    def program(self):
        r = self.r
        out = [
            "// Generated by tests/fuzz/gen.py; do not edit.",
            "int printf(const char *fmt, ...);",
            "",
            "unsigned tally;",
            "",
            "struct Inner {",
            "    int x;",
            "    char tag;",
            "};",
            "",
            "int *kept;",
            "int *same(int *p) { return p; }",
            "struct State {",
            "    int n;",
            "    struct Inner inner;",
            "    double d;",
            "};",
            "",
            "// The sign of a NaN result is unspecified (gcc may rewrite `a / -b` as `-a / b`),",
            "// so every NaN prints the same",
            "void show(const char *name, double v) {",
            "    if (v != v) {",
            '        printf("%s=nan\\n", name);',
            "    } else {",
            '        printf("%s=%.17g\\n", name, v);',
            "    }",
            "}",
            "",
        ]
        for i in range(r.randint(1, 4)):
            out += self.gen_helper(i)
            out.append("")

        ints = [f"v{i}" for i in range(5)]
        dbls = [f"d{i}" for i in range(3)]
        self.lines = []
        for v in ints:
            self.emit(f"int {v} = {r.randint(-100, 1000)};")
        for d in dbls:
            self.emit(f"double {d} = {r.choice(['0.0', '1.5', '-3.25', '7.0', '0.001'])};")
        self.emit("char c = 'a';")
        for ty, name, _ in WIDE_TYPES:
            self.emit(f"{ty} {name} = {r.choice(WIDE_LITERALS)};")
        self.emit("int arr[8];")
        self.emit("for (int i = 0; i < 8; i++) {")
        self.emit("    arr[i] = i * 3;")
        self.emit("}")
        self.emit("struct State s;")
        self.emit("s.n = 1;")
        self.emit("s.inner.x = 2;")
        self.emit("s.inner.tag = 'z';")
        self.emit("s.d = 0.25;")
        for _ in range(r.randint(6, 14)):
            self.stmt(ints, dbls, 2)
        self.emit('printf("ints:");')
        for v in ints:
            self.emit(f'printf(" %d", {v});')
        self.emit('printf("\\n");')
        for d in dbls:
            self.emit(f'show("{d}", {d});')
        self.emit('printf("c=%d arr=%d,%d s=%d,%d,%d\\n", c, arr[0], arr[7], s.n, s.inner.x, s.inner.tag);')
        fmts = " ".join(f"{n}={f}" for _, n, f in WIDE_TYPES)
        names = ", ".join(n for _, n, _ in WIDE_TYPES)
        self.emit(f'printf("{fmts}\\n", {names});')
        self.emit('show("s.d", s.d);')
        self.emit('printf("tally=%u\\n", tally);')
        self.emit(f"return (v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ arr[3] ^ s.inner.x) & 127;")
        out.append("int main() {")
        out += self.lines
        out.append("}")
        return "\n".join(out) + "\n"


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: gen.py SEED")
    sys.stdout.write(Gen(int(sys.argv[1])).program())


if __name__ == "__main__":
    main()
