#!/usr/bin/env python3
"""Generate a random C program full of initializer lists, for differential testing.

Usage: init_gen.py SEED

Builds random struct, union and array types, then initializes globals and locals of them
with lists that nest, leave out braces, stop early, jump with designators and override
earlier values. The program prints every scalar in every variable.
"""
import random
import sys

SCALARS = ["int", "char", "short", "long", "unsigned", "unsigned char", "double", "float", "_Bool", "char *"]
FORMATS = {"int": "%d", "char": "%d", "short": "%d", "long": "%ld", "unsigned": "%u",
           "unsigned char": "%d", "_Bool": "%d", "double": "%g", "float": "%g", "char *": "%s"}


class Array:
    def __init__(self, elem, n):
        self.elem, self.n = elem, n


class Struct:
    def __init__(self, tag, fields, is_union=False):
        self.tag, self.fields, self.is_union = tag, fields, is_union


def is_text(ty):
    return isinstance(ty, Array) and ty.elem in ("char", "unsigned char")


def declare(ty, name):
    """The C declaration of `name` as a `ty`."""
    if isinstance(ty, Array):
        return declare(ty.elem, f"{name}[{ty.n or ''}]")
    if isinstance(ty, Struct):
        return f"{'union' if ty.is_union else 'struct'} {ty.tag} {name}"
    return f"{'const ' if ty == 'char *' else ''}{ty}{'' if ty.endswith('*') else ' '}{name}"


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.structs = []
        self.is_global = True
        self.stop = False      # The current list ends, or a designator comes next
        # gcc and clang put a string without braces in the wrong place, or refuse it, when
        # it comes after the end of a `char` array that a designator led into
        self.after_designator = False

    # ---- types -------------------------------------------------------------
    def make_type(self, depth):
        r = self.r
        k = r.random()
        if depth > 0 and k < 0.25 and self.structs:
            return r.choice(self.structs)
        if depth > 0 and k < 0.45:
            return Array(self.make_type(depth - 1), r.randint(1, 4))
        if k < 0.55:
            return Array(r.choice(["char", "unsigned char"]), r.randint(1, 12))
        return r.choice(SCALARS)

    def make_struct(self, i):
        r = self.r
        if r.random() < 0.25:
            # Members of one size, so every byte is defined whichever was set
            pair = Struct(f"Pair{i}", [("lo", "short"), ("hi", "short")])
            self.structs.append(pair)
            fields = [("all", "unsigned"), ("i", "int"), ("pair", pair), ("arr", Array("short", 2)),
                      ("text", Array("char", 4))]
            r.shuffle(fields)
            self.structs.append(Struct(f"U{i}", fields, True))
        else:
            fields = [(f"m{k}", self.make_type(2)) for k in range(r.randint(1, 5))]
            self.structs.append(Struct(f"S{i}", fields))

    # ---- initializers ------------------------------------------------------
    def scalar(self, ty):
        r = self.r
        if ty == "char *":
            return r.choice(['"a"', '"two words"', '""', '"x\\ty"'])
        if ty in ("double", "float"):
            v = r.choice(["0.5", "-2.25", "3", "1e3", "0"])
        elif ty in ("unsigned", "unsigned char"):
            v = r.choice(["0", "1", "200", "255", "'z'"])
        else:
            v = str(r.randint(-120, 120))
        if not self.is_global and r.random() < 0.3:
            v = f"{v} + one - 1" if ty not in ("double", "float") else f"{v} * one"
        return v

    def string(self, n):
        return '"' + "".join(self.r.choice("abcXYZ 09") for _ in range(self.r.randint(0, n))) + '"'

    def members(self, ty):
        if isinstance(ty, Array):
            n = ty.n or 5
            return [(f"[{i}]", ty.elem) for i in range(n)]
        return [(f".{name}", t) for name, t in ty.fields]

    def whole(self, ty):
        """An initializer for all of `ty`: braces, a string, a value, or None."""
        r = self.r
        if not isinstance(ty, (Array, Struct)):
            return self.scalar(ty) if r.random() < 0.95 else "{" + self.scalar(ty) + "}"
        if is_text(ty) and r.random() < 0.6:
            return self.string(ty.n or 9) if r.random() < 0.8 else "{" + self.string(ty.n or 9) + "}"
        if isinstance(ty, Struct) and not self.is_global and r.random() < 0.15:
            return f"v{ty.tag}"
        return self.braced(ty)

    def braced(self, ty):
        items = []
        saved = self.stop, self.after_designator
        self.stop = self.after_designator = False
        self.fill(ty, 0, items)
        for _ in range(self.r.choice([0, 0, 0, 1, 1, 2])):
            self.stop = False
            self.designated(ty, "", items)
        self.stop, self.after_designator = saved
        if not items:
            items.append(self.first_item(ty))
        return "{ " + ", ".join(items) + self.r.choice(["", "", ","]) + " }"

    def first_item(self, ty):
        while isinstance(ty, (Array, Struct)):
            ty = self.members(ty)[0][1]
        return self.scalar(ty)

    def fill(self, ty, start, items):
        """Items for the members of `ty` from `start` on, in order. A list that is not in
        braces of its own can only stop early if everything around it does too."""
        members = self.members(ty)
        for i in range(start, len(members)):
            if isinstance(ty, Struct) and ty.is_union and i > start:
                return
            if self.stop or self.r.random() < 0.08:
                self.stop = True
                return
            self.member(members[i][1], "", items)
        if isinstance(ty, Array) and not ty.n:
            self.stop = True

    def member(self, ty, prefix, items, inner=False):
        """Initializes a `ty`. `inner`: as the first part of something whose braces were left
        out, so a brace here would open that instead."""
        if not isinstance(ty, (Array, Struct)):
            if ty == "char *" and self.after_designator and not prefix:
                items.append("0")
            else:
                items.append(prefix + (self.scalar(ty) if inner else self.whole(ty)))
        elif not inner and self.r.random() < 0.65:
            text = self.whole(ty)
            if is_text(ty) and self.after_designator and not prefix and text[0] != "{":
                text = "{" + text + "}"
            items.append(prefix + text)
        elif is_text(ty) and self.r.random() < 0.5 and (prefix or not self.after_designator):
            items.append(prefix + self.string(ty.n or 9))
        else:
            self.member(self.members(ty)[0][1], prefix, items, True)
            if not (isinstance(ty, Struct) and ty.is_union):
                self.fill(ty, 1, items)

    def designated(self, ty, path, items):
        members = self.members(ty)
        i = self.r.randrange(len(members))
        self.after_designator = True
        name, mty = members[i]
        if isinstance(mty, (Array, Struct)) and self.r.random() < 0.5:
            self.designated(mty, path + name, items)
        else:
            self.member(mty, f"{path}{name} = ", items)
        if not (isinstance(ty, Struct) and ty.is_union) and self.r.random() < 0.6:
            self.fill(ty, i + 1, items)
        else:
            self.stop = True

    # ---- output ------------------------------------------------------------
    def show(self, ty, place, out, depth=1):
        pad = "    " * depth
        if isinstance(ty, Array):
            i = f"i{depth}"
            n = ty.n or f"(int)(sizeof({place}) / sizeof({place}[0]))"
            out.append(f"{pad}for (int {i} = 0; {i} < {n}; {i}++) {{")
            self.show(ty.elem, f"{place}[{i}]", out, depth + 1)
            out.append(f"{pad}}}")
        elif isinstance(ty, Struct) and ty.is_union:
            out.append(f'{pad}printf(" %u", {place}.all);')
        elif isinstance(ty, Struct):
            for name, t in ty.fields:
                self.show(t, f"{place}.{name}", out, depth)
        elif ty == "char *":
            out.append(f"{pad}{{ const char *p = {place}; printf(\" %s\", p ? p : \"-\"); }}")
        else:
            out.append(f'{pad}printf(" {FORMATS[ty]}", {place});')

    def variables(self, prefix, count):
        out, names = [], []
        for i in range(count):
            ty = self.make_type(3)
            if not isinstance(ty, (Array, Struct)) or self.r.random() < 0.3:
                ty = Array(ty, 0) if self.r.random() < 0.6 else self.r.choice(self.structs)
            name = f"{prefix}{i}"
            out.append(f"{declare(ty, name)} = {self.whole(ty)};")
            names.append((name, ty))
        return out, names

    def program(self):
        r = self.r
        for i in range(r.randint(2, 5)):
            self.make_struct(i)
        out = ["// Generated by tests/fuzz/init_gen.py; do not edit.", "int printf(const char *fmt, ...);", ""]
        for s in self.structs:
            out.append(f"{'union' if s.is_union else 'struct'} {s.tag} {{")
            out += [f"    {declare(t, name)};" for name, t in s.fields]
            out.append("};")
        decls, globals_ = self.variables("g", r.randint(2, 5))
        out += [self.r.choice(["", "static ", "const "]) + d if "const" not in d else d for d in decls]
        out += ["", "// Leaves junk on the stack for the next call's variables", "int dirty(void) {",
                "    int junk[600];", "    for (int i = 0; i < 600; i++) junk[i] = -1 - i;", "    return junk[5];", "}", ""]
        for name, ty in globals_:
            self.is_global = True
            out += [f"void show_{name}(void) {{", f'    printf("{name}:");']
            self.show(ty, name, out)
            out += ['    printf("\\n");', "}"]
        values = [f"    {declare(s, 'v' + s.tag)} = {self.braced(s)};" for s in self.structs]
        self.is_global = False
        for f in range(r.randint(1, 3)):
            decls, names = self.variables(f"l{f}_", r.randint(1, 3))
            out += ["", f"void local{f}(int one) {{"] + values + ["    " + d for d in decls]
            for name, ty in names:
                out.append(f'    printf("{name}:");')
                self.show(ty, name, out)
                out.append('    printf("\\n");')
            out.append("}")
            globals_.append((f"local{f}", None))
        out += ["", "int main(void) {"]
        for name, ty in globals_:
            out.append("    dirty();")
            out.append(f"    {name}(1);" if ty is None else f"    show_{name}();")
        out += ["    return 0;", "}"]
        return "\n".join(out) + "\n"


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: init_gen.py SEED")
    sys.stdout.write(Gen(int(sys.argv[1])).program())


if __name__ == "__main__":
    main()
