#!/usr/bin/env python3
"""Random programs that read, write and initialize bit-fields: usage: bits_gen.py SEED

Each prints every member after every step, and the bytes of the structs at the end.
"""
import random
import sys

TYPES = [("unsigned", 32, False), ("int", 32, True), ("unsigned char", 8, False), ("signed char", 8, True),
         ("unsigned short", 16, False), ("short", 16, True), ("_Bool", 1, False),
         ("unsigned long", 64, False), ("long", 64, True)]
OPS = ["+=", "-=", "*=", "^=", "|=", "&="]


def main(seed):
    r = random.Random(seed)
    out = ["#include <stdio.h>", "#include <string.h>"]
    fields = []  # (name, width or 0, bits of the type, signed)
    packed = r.random() < 0.3
    lines = []
    for i in range(r.randint(3, 9)):
        ty, bits, signed = r.choice(TYPES)
        k = r.random()
        if k < 0.12:
            lines.append(f"    {ty if bits > 1 else 'int'} : {r.randint(0, min(bits, 9)) if bits > 1 else 0};")
        if k < 0.8:
            # gcc computes in odd widths above 32 bits, which no other compiler does
            width = 1 if bits == 1 else r.randint(1, min(bits, 32)) if r.random() < 0.85 else bits
            lines.append(f"    {ty} f{i} : {width};")
            fields.append((f"f{i}", width, bits, signed))
        else:
            lines.append(f"    {ty} f{i};")
            fields.append((f"f{i}", 0, bits, signed))
    out += ["struct S {"] + lines + ["}" + (" __attribute__((packed))" if packed else "") + ";"]

    def value():
        return str(r.choice([0, 1, -1, 2, 3, 5, 7, 100, 255, -128, 65535, 12345678, -99999, r.randint(-2**31 + 1, 2**31 - 1)]))

    def init():
        if r.random() < 0.5:
            return "{ " + ", ".join(value() for _ in fields[:r.randint(1, len(fields))]) + " }"
        return "{ " + ", ".join(f".{r.choice(fields)[0]} = {value()}" for _ in range(r.randint(1, 5))) + " }"

    out.append(f"struct S g = {init()};")
    out.append(f"static struct S table[2] = {{ {init()}, {init()} }};")
    out.append("void show(const struct S *s) {")
    for f in fields:
        out.append(f'    printf("%ld ", (long)s->{f[0]});')
    out += ['    printf("\\n");', "}", "struct S pass(struct S s) {",
            f"    s.{r.choice(fields)[0]} = {value()};", "    return s;", "}",
            "int main(void) {", f"    struct S a = {init()};", "    struct S *p = &g;", "    long n = 0;",
            "    show(&a); show(p); show(&table[0]); show(&table[1]);"]
    for _ in range(r.randint(8, 20)):
        s = r.choice(["a.", "p->", "table[1]."])
        t = r.choice(["a.", "p->", "table[n & 1]."])
        f, g = r.choice(fields), r.choice(fields)
        x, y = s + f[0], t + g[0]
        k = r.random()
        if k < 0.25:
            out.append(f"    {x} = {value()};")
        elif k < 0.40:
            out.append(f"    {x} = {y};")
        elif k < 0.55:
            out.append(f"    {x} {r.choice(OPS)} {r.choice([str(r.randint(-9, 9)), y])};")
        elif k < 0.63:
            out.append(f"    n = {r.choice(['++' + x, x + '++', '--' + x, x + '--'])};" if f[2] > 1 else f"    n = ++{x};")
        elif k < 0.70:
            out.append(f"    n = ({x} = {value()});")
        elif k < 0.76:
            out.append(f"    n = ({x} = {value()}) - 1 < 0;")
        elif k < 0.82:
            out.append(f"    n = ({x} - {y} < 0) + (~{x} < 0) + (-{y} > 0) + (int)sizeof({x} + 0);")
        elif k < 0.88:
            out.append(f"    n = ({x} ? {y} : -1) < 0;")
        elif k < 0.92:
            out.append(f'    printf("%d ", {x} == {y});')
        elif k < 0.96:
            out.append("    a = pass(*p);")
        else:
            out.append(f"    if ({x} > {y}) {x} >>= 1; else {x} /= 3;")
        out.append('    printf("%ld: ", n); show(&a); show(p); show(&table[1]);')
    out += ["    unsigned char raw[sizeof(struct S)];", "    unsigned sum = 0;"]
    for s in ("g", "table[1]"):   # Static, so that the padding is zero as well
        out.append(f"    memcpy(raw, &{s}, sizeof raw);")
        out.append('    for (unsigned i = 0; i < sizeof raw; i++) printf("%02x", raw[i]);')
        out.append('    printf("\\n");')
    out += ["    return (int)(sum & 127);", "}"]
    print("\n".join(out))


if __name__ == "__main__":
    main(int(sys.argv[1]))
