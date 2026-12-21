#!/usr/bin/env python3
"""Random programs that pass heap pointers around: usage: own_gen.py SEED

Many are wrong, and the compiler may reject any of them. One that it accepts, and that runs
without a double free or a use after free when built with gcc, must do so when built with
cc_rust as well: the free() calls it inserts must not break the program.
`touch` reads the memory; own.sh defines it in a file built with AddressSanitizer.
"""
import random
import sys


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.out = [
            "#include <stdlib.h>", "#include <string.h>",
            "void touch(const char *p);",
            "struct Box { char *p; struct Box *next; char text[8]; };",
            "char *g0, *g1;", "const char *gc;", "struct Box gb;",
            "char *make(void) { char *p = malloc(16); if (!p) exit(1); p[0] = 'a'; p[1] = 0; return p; }",
            "void box_look(struct Box b) { if (b.p) touch(b.p); }",
            "void box_keep(struct Box b) { struct Box c = b; gb = c; }",
            "void box_part(struct Box b) { char *k = b.p; g1 = k; }",
            "char *box_get(struct Box b) { return b.p; }",
            "struct Box box_same(struct Box b) { return b; }",
            "void box_at(struct Box *b) { if (b->p) touch(b->p); }",
        ]
        self.funcs = []  # (name, parameter count, returns a pointer)

    def ptr(self, vs):
        r = self.r
        v = r.choice(vs)
        k = r.random()
        if k < 0.72:
            return v
        if k < 0.80:
            return f"{v} + 1"
        if k < 0.86:
            return f"strcpy({v}, \"b\")"
        if k < 0.90:
            return f"strchr({v}, 0)"
        if k < 0.93:
            return f"&{v}[1]"
        return self.call(vs, True) or v

    def call(self, vs, want_result):
        fs = [f for f in self.funcs if f[2] or not want_result]
        if not fs:
            return None
        name, n, _ = self.r.choice(fs[-6:])
        return f"{name}({', '.join(self.r.choice(vs) for _ in range(n))})"

    def stmts(self, vs, n, depth, ret):
        r = self.r
        out = []
        vs = list(vs)
        for _ in range(n):
            k = r.random()
            v = r.choice(vs)
            if k < 0.16 and len(vs) < 7:
                new = f"v{len(vs)}_{r.randrange(1000)}"
                if r.random() < 0.55:
                    out.append(f"char *{new} = malloc(16); if (!{new}) exit(1); {new}[0] = 'a'; {new}[1] = 0;")
                else:
                    const = "const " if r.random() < 0.15 else ""
                    out.append(f"{const}char *{new} = {self.ptr(vs)};")
                    if const:
                        out.append(f"touch({new});")
                        continue
                vs.append(new)
            elif k < 0.30:
                out.append(f"if ({v}) touch({v});")
            elif k < 0.34:
                out.append(r.choice(["if (gc) touch(gc);", "{ char *k = gb.p; if (k) touch(k); }",
                                     "{ char *k = g0; if (k) touch(k); }", "{ char *k = g1; if (k) touch(k); }"]))
            elif k < 0.40:
                out.append(f"free({v});")
            elif k < 0.62:
                c = self.call(vs, False)
                if c:
                    out.append(c + ";")
            elif k < 0.70:
                out.append(f"{v} = {self.ptr(vs)};")
            elif k < 0.74:
                e = self.ptr(vs)
                out.append(r.choice([
                    f"g0 = {e};", f"g1 = {e};", f"gc = {e};", f"gb.p = {e};",
                    f"{{ const char *k = {e}; gc = k; }}",
                    f"{{ char *k = {e}; char *m = k; g0 = m; }}",
                    f"{{ const char *k = {e}; char *m = (char *)k; if (m) touch(m); }}",
                    f"{{ const char *k = {e}; g1 = (char *)k; }}", f"{{ const char *k = {e}; free((char *)k); }}",
                    f"{{ const char *k = {e}; {v} = (char *)k; }}",
                    f"{{ long n1 = (long){e}; {v} = (char *)n1; }}", f"free((char *)(long){e});",
                    f"{{ long n1 = (long){e}; g0 = (char *)n1; }}", f"{{ char *k = (char *)((long){e} + 1); touch(k); }}",
                    f"{{ long n1 = (long){e}; if (n1) free((char *)n1); }}",
                    f"{{ struct Box b = {{ {e}, 0, \"\" }}; gb = b; }}",
                    f"{{ struct Box *q = &gb; q->p = {e}; }}"]))
            elif k < 0.765:
                b = f"b{r.randrange(10000)}"
                out.append(f"struct Box {b} = {{ {self.ptr(vs)}, 0, \"\" }};")
                for _ in range(r.randint(1, 3)):
                    out.append(r.choice([
                        f"box_look({b});", f"box_keep({b});", f"box_part({b});", f"box_at(&{b});",
                        f"{{ char *k = box_get({b}); if (k) touch(k); g0 = k; }}", f"{v} = box_get({b});",
                        f"{{ struct Box c = box_same({b}); if (c.p) touch(c.p); }}", f"gb = box_same({b});",
                        f"{{ struct Box c = {b}; if (c.p) touch(c.p); }}", f"{{ char *k = {b}.p; if (k) touch(k); }}",
                        f"{b}.p = {self.ptr(vs)};", f"if ({b}.p) touch({b}.p);", f"g1 = {b}.p;"]))
            elif k < 0.79:
                w = r.choice(vs)
                out.append(f"{{ struct Box b = {{ {w}, 0, \"\" }}; if (b.p) touch(b.p); "
                           + r.choice(["", f"{v} = b.p; ", "touch(b.text); "]) + "}")
            elif k < 0.82:
                out.append(f"{{ char **pp = &{v}; if (*pp) touch(*pp); }}")
            elif k < 0.85 and ret:
                out.append(f"if (n > {r.randrange(4)}) return {self.ptr(vs)};" if ret == "ptr" else "if (n > 1) return;")
            elif k < 0.90 and depth > 0:
                # A scope that is entered again, left early, or whose pointer is not always set
                new, lab = f"w{r.randrange(100000)}", f"l{r.randrange(100000)}"
                get = f"{new} = malloc(16); if (!{new}) exit(1); {new}[0] = 'b'; {new}[1] = 0;"
                body = " ".join(self.stmts(vs + [new], r.randint(0, 2), 0, ret))
                out.append(r.choice([
                    f"for (int i = 0; i < 3; i++) {{ char *{new}; if (i == n) {{ {get} {body} }} }}",
                    f"switch (n) {{ case 0:; char *{new}; {get} {body} break; case 1: {new} = 0; default: break; }}",
                    f"{{ int c = 0; {lab}:; char *{new}; {get} {body} if (c++ < 2) goto {lab}; }}",
                    f"{{ char *{new} = 0; if (n > 2) goto {lab}; {get} {body} {lab}: if ({new}) touch({new}); }}",
                    f"for (int i = 0; i < 3; i++) {{ char *{new}; {get} if (i == n) goto {lab}; {body} }} {lab}:;",
                    f"while (n < 9) {{ char *{new}; {get} {body} if (n) break; goto {lab}; }} {lab}:;"]))
            elif depth > 0:
                body = self.stmts(vs, r.randint(1, 3), depth - 1, ret)
                head = r.choice([f"if (n > {r.randrange(4)}) {{", "for (int i = 0; i < 2; i++) {", "{"])
                out.append(head + " " + " ".join(body) + " }")
        return out

    def program(self):
        r = self.r
        for i in range(r.randint(2, 5)):
            params = [f"p{j}" for j in range(r.randint(1, 2))]
            is_ptr = r.random() < 0.5
            body = self.stmts(params, r.randint(1, 3), 1, "ptr" if is_ptr else "void")
            if is_ptr:
                body.append(f"return {self.ptr(params)};")
            head = f"{'char *' if is_ptr else 'void '}f{i}({', '.join('char *' + p for p in params)})"
            self.out.append(head + " { int n = 1; (void)n; " + "\n    ".join(body) + " }")
            self.funcs.append((f"f{i}", len(params), is_ptr))
        self.out.append("int run(int n) {")
        self.out.append("    char *v0 = malloc(16); if (!v0) exit(1); v0[0] = 'a'; v0[1] = 0;")
        self.out += ["    " + s for s in self.stmts(["v0"], r.randint(3, 6), 2, None)]
        self.out += ["    return 0;", "}", "int main(void) { for (int n = 0; n < 5; n++) run(n); return 0; }"]
        return "\n".join(self.out) + "\n"


if __name__ == "__main__":
    sys.stdout.write(Gen(int(sys.argv[1])).program())
