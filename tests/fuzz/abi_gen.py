#!/usr/bin/env python3
"""Generates a random test of passing and returning structs by value.

Usage: abi_gen.py SEED OUTDIR

Writes three C files to OUTDIR:
  support.c  fills and hashes every struct through pointers; always compiled by gcc, so
             the structs can use members cc_rust cannot access yet (bit-fields)
  callee.c   functions taking and returning structs by value
  caller.c   calls them
Compiling callee.c and caller.c with either compiler must give the same output.
"""
import random
import sys

INTS = ["_Bool", "char", "signed char", "unsigned char", "short", "unsigned short", "int",
        "unsigned int", "long", "unsigned long"]
FLOATS = ["float", "double"]
# What the default promotions leave, so it can be read back with va_arg
VARIADIC = ["int", "long", "unsigned long", "double", "long double"]


def note(t):
    """The function that prints a scalar of type `t`"""
    return "note_ldouble" if t == "long double" else "note_double" if t in FLOATS else "note_long"


def attributes(rng, chance, packed=0.5):
    """`packed` and `aligned` in some spelling, or nothing"""
    if rng.random() >= chance:
        return ""
    words = []
    if rng.random() < packed:
        words.append(rng.choice(["packed", "__packed__"]))
    if not words or rng.random() < 0.3:
        words.append(rng.choice(["aligned", "aligned(1)", "aligned(2)", "__aligned__(4)", "aligned(8)",
                                 "aligned(sizeof(double) * 2)", "aligned(32)", "aligned(64)"]))
    rng.shuffle(words)
    if rng.random() < 0.3:
        return "".join(f" __attribute__(({word}))" for word in words)
    return f" __attribute__(({', '.join(words)}))"


class Anonymous:
    """An unnamed struct or union member: its members are reached without a name"""
    def __init__(self, rng, prefix):
        self.is_union = rng.random() < 0.5
        self.members = [(rng.choice(INTS + FLOATS * 3), f"{prefix}_{k}") for k in range(rng.randint(1, 3))]
        self.attrs = attributes(rng, 0.15)

    def declaration(self):
        body = " ".join(f"{ty} {name};" for ty, name in self.members)
        return f"{'union' if self.is_union else 'struct'} {{ {body} }}{self.attrs}"

    def names(self):
        return [name for _, name in (self.members[-1:] if self.is_union else self.members)]


class Aggregate:
    def __init__(self, rng, index, earlier):
        self.name = f"{'union' if rng.random() < 0.15 else 'struct'} T{index}"
        self.members = []  # (declaration, [accessor], is_long_double, bits)
        flavor = rng.choice(["mixed", "mixed", "float", "int"])
        for m in range(rng.choice([1, 1, 2, 2, 2, 3, 3, 4, 6])):
            name = f"m{m}"
            roll = rng.random()
            if earlier and roll < 0.15:
                inner = rng.choice(earlier)
                self.members.append((f"{inner.name} {name}", inner, name))
                continue
            if roll > 0.88:
                inner = Anonymous(rng, name)
                self.members.append((inner.declaration(), inner, name))
                continue
            if roll < 0.18:
                self.members.append((f"long double {name}", "long double", name))
                continue
            if roll < 0.28 and flavor != "float":
                base, size = rng.choice([("_Bool", 1), ("int", 32), ("unsigned int", 32), ("long", 64), ("short", 16)])
                width = rng.randint(1, size)
                self.members.append((f"{base} {name} : {width}", "bits", name))
                continue
            types = {"mixed": INTS + FLOATS * 3, "float": FLOATS, "int": INTS}[flavor]
            ty = rng.choice(types)
            if rng.random() < 0.25:
                n = rng.randint(1, 4)
                self.members.append((f"{ty} {name}[{n}]", (ty, n), name))
            else:
                self.members.append((f"{ty} {name}", ty, name))
        # Half the types have no attributes at all, to keep testing the plain layouts
        some = rng.random() < 0.5
        self.members = [(decl + (attributes(rng, 0.2) if some else ""), kind, name)
                        for decl, kind, name in self.members]
        self.before = attributes(rng, 0.1 if some else 0)
        self.after = attributes(rng, 0.35 if some else 0, 0.8)
        # An alias with its own alignment, which must not change how the struct is passed
        self.alias = f"A{index}"
        self.alias_attrs = attributes(rng, 0.3 if some else 0, 0)
        self.flexible = self.name.startswith("struct") and rng.random() < 0.08

    def definition(self):
        body = "".join(f"    {decl};\n" for decl, _, _ in self.members)
        body += "    int tail[];\n" if self.flexible else ""
        kind, tag = self.name.split()
        return (f"{kind}{self.before} {tag} {{\n{body}}}{self.after};\n"
                f"typedef {self.name} {self.alias}{self.alias_attrs};\n"
                f"struct P{tag} {{ char c; {self.name} t; }};\n"
                f"struct Q{tag} {{ char c; {self.alias} t; }};\n")

    def layout(self):
        """Expressions that show where everything is"""
        tag = self.name.split()[1]
        yield f"sizeof({self.name})"
        yield f"__builtin_offsetof(struct P{tag}, t)"
        yield f"__builtin_offsetof(struct Q{tag}, t)"
        for _, kind, name in self.members:
            if isinstance(kind, Anonymous):
                yield from (f"__builtin_offsetof({self.name}, {inner})" for _, inner in kind.members)
            elif kind != "bits":
                yield f"__builtin_offsetof({self.name}, {name})"

    def leaves(self, prefix):
        # One member of a union: writing another would overwrite it
        members = self.members[-1:] if self.name.startswith("union") else self.members
        for _, kind, name in members:
            if isinstance(kind, Aggregate):
                yield from kind.leaves(f"{prefix}{name}.")
            elif isinstance(kind, Anonymous):
                yield from (prefix + inner for inner in kind.names())
            elif isinstance(kind, tuple):
                for i in range(kind[1]):
                    yield f"{prefix}{name}[{i}]"
            else:
                yield f"{prefix}{name}"


def main():
    seed, outdir = int(sys.argv[1]), sys.argv[2]
    rng = random.Random(seed)
    types = []
    for i in range(12):
        types.append(Aggregate(rng, i, types))
    tag = {t.name: i for i, t in enumerate(types)}

    header = "#include <stdarg.h>\n\n" + "\n".join(t.definition() for t in types) + "\n"
    header += "void note_long(long v);\nvoid note_double(double v);\nvoid note_ldouble(long double v);\n"
    header += "void check_aligned(const void *p, long align);\n"
    for t in types:
        header += f"void fill{tag[t.name]}({t.name} *s, int seed);\nvoid note{tag[t.name]}(const {t.name} *s);\n"

    support = "#include <stdio.h>\n" + header
    support += 'void note_long(long v) { printf("%ld\\n", v); }\n'
    support += 'void note_double(double v) { printf("%.17g\\n", v); }\n'
    support += 'void note_ldouble(long double v) { printf("%.21Lg\\n", v); }\n'
    support += ('void check_aligned(const void *p, long align) {\n'
                '    if ((unsigned long)p % align) printf("misaligned for %ld\\n", align);\n}\n')
    for t in types:
        i = tag[t.name]
        support += f"void fill{i}({t.name} *s, int seed) {{\n    (void)s; (void)seed;\n"
        for n, leaf in enumerate(t.leaves("s->")):
            support += f"    {leaf} = (seed * 31 + {n * 7 + 1}) % 113;\n"
        support += f"}}\nvoid note{i}(const {t.name} *s) {{\n    double h = 0;\n"
        for leaf in t.leaves("s->"):
            support += f"    h = h * 1.25 + (double){leaf};\n"
        support += '    printf("%.17g\\n", h);\n}\n'

    protos, callee, caller = "", "", "int main(void) {\n"
    for t in types:
        caller += "".join(f"    note_long({e});\n" for e in t.layout())
    for f in range(20):
        params = []
        for _ in range(rng.choice([0, 1, 2, 3, 4, 6, 9, 12])):
            params.append(rng.choice(types) if rng.random() < 0.6 else rng.choice(INTS + FLOATS * 2 + ["long double"]))
        ret = rng.choice(types) if rng.random() < 0.8 else rng.choice(INTS + FLOATS + ["long double"])
        extra = []
        if params and rng.random() < 0.3:
            extra = [rng.choice(VARIADIC) for _ in range(rng.choice([1, 3, 8, 14]))]
        if extra:
            params.append("int")   # va_start's parameter must not be float, char or short

        def spell(t):
            return t.name if isinstance(t, Aggregate) else t

        plist = ", ".join(f"{spell(t)} a{i}" for i, t in enumerate(params)) + (", ..." if extra else "")
        proto = f"{spell(ret)} f{f}({plist or 'void'})"
        protos += proto + ";\n"

        callee += proto + " {\n"
        if extra:
            callee += f"    va_list ap;\n    va_start(ap, a{len(params) - 1});\n"
        for i, t in enumerate(params):
            if isinstance(t, Aggregate):
                callee += f"    check_aligned(&a{i}, __builtin_offsetof(struct P{t.name.split()[1]}, t));\n"
                callee += f"    note{tag[t.name]}(&a{i});\n"
            else:
                callee += f"    {note(t)}(a{i});\n"
        for t in extra:
            callee += f"    {note(t)}(va_arg(ap, {t}));\n"
        if extra:
            callee += "    va_end(ap);\n"
        if isinstance(ret, Aggregate):
            callee += f"    {ret.name} r;\n    fill{tag[ret.name]}(&r, {f + 50});\n"
            if rng.random() < 0.3:
                callee += f"    {ret.name} *p = &r;\n    return *p;\n}}\n"
            else:
                callee += "    return r;\n}\n"
        else:
            callee += f"    return {f + 3};\n}}\n"

        caller += "    {\n"
        args = []
        for i, t in enumerate(params):
            if isinstance(t, Aggregate):
                aligned = rng.choice([0, 0, 0, 16, 32, 128])
                attr = f" __attribute__((aligned({aligned})))" if aligned else ""
                caller += f"        {rng.choice([t.name, t.alias])} a{i}{attr};\n"
                caller += f"        check_aligned(&a{i}, {aligned or 1});\n        fill{tag[t.name]}(&a{i}, {f * 20 + i});\n"
                args.append(f"a{i}")
            else:
                args.append(f"({t}){rng.randint(0, 100)}{'.5' if t in FLOATS or t == 'long double' else ''}")
        for t in extra:
            args.append(f"({t}){rng.randint(0, 1000)}{'.25L' if t == 'long double' else ''}")
        call = f"f{f}({', '.join(args)})"
        if rng.random() < 0.4:   # The same call through a function pointer
            types_only = ", ".join(spell(t) for t in params) + (", ..." if extra else "")
            caller += f"        {spell(ret)} (*fp)({types_only or 'void'}) = f{f};\n"
            call = rng.choice(["fp", "(*fp)"]) + call[len(f"f{f}"):]
        if isinstance(ret, Aggregate):
            caller += f"        {ret.name} r = {call};\n        note{tag[ret.name]}(&r);\n"
        else:
            caller += f"        {note(ret)}({call});\n"
        # The arguments are copies: the callee must not have changed ours
        for i, t in enumerate(params):
            if isinstance(t, Aggregate):
                caller += f"        note{tag[t.name]}(&a{i});\n"
        caller += "    }\n"
    caller += "    return 0;\n}\n"

    for name, text in [("support.c", support), ("callee.c", header + protos + callee),
                       ("caller.c", header + protos + caller)]:
        with open(f"{outdir}/{name}", "w") as out:
            out.write(text)


if __name__ == "__main__":
    main()
