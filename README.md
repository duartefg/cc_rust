# cc_rust

[![CI](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml/badge.svg)](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml)

A Rust-inspired C compiler written in pure C11, featuring a multi-stage IR pipeline (`AST` -> `HIR` -> `MIR`), `rustc`-style span diagnostics, compile-time ownership/borrow safety checks, automatic drop elaboration (`free()` insertion), and System V AMD64 (`x86_64`) assembly code generation.

## Architecture

- **Lexer & Token-Stream Preprocessor (`lexer.c`, `pp.c`):** Handles `#include`, `#define` (object & function-like macros), `#ifdef`/`#ifndef`/`#else`/`#endif`, and tracks macro expansion `Span` origins.
- **Arena Allocator & String Interner (`arena.c`):** Chunked bump-pointer memory management paired with FNV-1a string interning for $O(1)$ identifier equality.
- **Diagnostic Engine (`diag.c`):** `rustc`-style ANSI terminal diagnostics with underlined source snippets and macro expansion traces.
- **Recursive-Descent + Pratt Parser (`parser.c`):** Parses functions, structs, `typedef` aliases, fixed-size arrays, pointers, `for`/`while`/`if`/`else`/`switch`/`case` control flow with `break`/`continue`, char literals, hex literals, and full C operator precedence, including bitwise `& | ^ ~`, shifts `<< >>`, and every compound assignment (`+= -= *= /= %= &= |= ^= <<= >>=`). Variadic functions can be declared, defined, and called (`int printf(const char *fmt, ...)`), with built-in `va_list`, `va_start`, `va_arg`, `va_end`, and `va_copy`; `#include <stdarg.h>` is accepted but not required.
- **HIR & Type Checker (`typeck.c`):** Resolves struct byte layouts and alignment, array-to-pointer decay, scoped symbol tables, and type safety, and rejects non-integer operands for `%`, bitwise operators, and shifts. C's implicit numeric conversions (mixed `int`/`float`/`double` arithmetic, assignments, arguments, and returns) become explicit cast nodes visible in `--emit-hir`.
- **MIR CFG, Safety Checker & Drop Elaboration (`mir.c`):** Lowers functions into basic blocks (`BasicBlock`), turning `&&`/`||` into branches so they short-circuit, and runs forward dataflow analysis to catch:
  - Uninitialized variable reads
  - Dangling stack pointers (`return &local`)
  - Use-after-free & double-free
  - Use-after-move (`note: value moved here`); a heap pointer passed through `...` (e.g. to `printf`) is borrowed, not moved
  - Automatic `free()` insertion & conditional drop flags at scope exit
  - Per-field ownership: a heap pointer stored in a struct field (`s.buf`, or nested `o.in.buf`) is tracked like a local, so it is auto-freed when the struct goes out of scope, and use-after-free, double-free and use-after-move are caught on the field. Copying a struct (`b = a`), passing it by value, or returning it moves its owned fields; using the source afterwards is an error.
  - Shared & mutable borrows, checked like Rust's non-lexical lifetimes. A pointer to `const T` is a shared borrow; `&x` or `&*p` stored in a plain `T *` is a mutable borrow (a reborrow when taken from `p`); converting an owned `p` to `const T *` (`const int *r = p;`, or passing `p` to a `const int *` parameter) lends it instead of moving it. A borrow lasts until the last use of any pointer derived from it. While it is alive:
    - a shared borrow forbids assigning, mutably borrowing, moving or `free()`ing the borrowed memory, but allows reads and more shared borrows;
    - a mutable borrow forbids any other access to it, including reads (``cannot use `x` because it is mutably borrowed``);
    - the owner must outlive it (`` `x` does not live long enough ``, or `` `*p` is freed when `p` goes out of scope, but it is still borrowed ``).
    Borrows are tracked per struct field, so disjoint fields can be borrowed independently. A function returning a pointer is assumed to borrow from all its pointer arguments, like Rust's lifetime elision. Converting `const T *` to `T *` is a type error, so a shared borrow cannot be upgraded. Array elements are not tracked (`a[i]` is pointer arithmetic), so `swap(&a[i], &a[j])` is allowed.
  - Address escape: once `&x` is taken, code the checker cannot see may free the pointers in `x`, so they are no longer auto-freed (this prevents a double free with cleanup functions like `release(&s)`)
- **x86_64 Code Generator (`codegen.c`):** Emits System V AMD64 assembly (`.s`) and links native Linux binaries via `gcc`. Keeps `%rsp` 16-byte aligned at every call, passes the 7th and later arguments on the stack, and copies structs across their full size. `float`/`double` arithmetic uses SSE instructions, with NaN-correct comparisons and truncating conversions, and floating arguments and return values travel in `%xmm` registers per the ABI. Variadic functions save the argument registers to a register save area, and `va_list` uses the System V layout, so it can be passed straight to libc's `vprintf` family.

## Build & Usage

```bash
make

# Compile a C program to a native Linux binary
./cc_rust tests/features_test.c -o features_test
./features_test

# Inspect intermediate representations or assembly
./cc_rust tests/auto_drop_test.c --emit-ast
./cc_rust tests/auto_drop_test.c --emit-hir
./cc_rust tests/auto_drop_test.c --emit-mir
./cc_rust tests/auto_drop_test.c -S -o out.s
```

## Testing

```bash
make test
```

Compiles and runs the programs in `tests/`, checking their output. It also links against `gcc`-built harnesses to check that call sites are 16-byte aligned and that `float`/`double` arguments and returns interoperate with `gcc` code in both directions, and that unsafe or ill-typed programs, such as a use-after-move or bitwise operators on `double`, are rejected at compile time. CI runs the same suite on every push.

Safety checker tests are data-driven:

- `tests/reject/*.c`: each program must fail to compile with exactly the diagnostics listed in its `// expect-error:` (and `// expect-note:`) header lines, and no others.
- `tests/accept/*.c`: each program must compile cleanly and exit with the status in its `// expect-exit:` header, guarding against false positives. CI also runs these under Valgrind to verify that automatic drop insertion neither leaks nor double-frees.

To add a case, drop a new file into either directory.

### Differential testing against gcc

`make test` also compiles every program in `tests/diff/` (plus `float_test.c` and `variadic_test.c`) with both cc_rust and gcc, and requires identical output and exit status. It then does the same for 40 randomly generated programs (`tests/fuzz/gen.py`, seeds 1–40). Random programs are first run under gcc's UndefinedBehaviorSanitizer and skipped if they hit undefined behavior, so only well-defined programs are compared.

```bash
tests/difftest.sh path/to/program.c   # compare one program against gcc
make fuzz                             # 200 programs from a fresh random seed
make fuzz SEED=1000 N=500             # a specific, reproducible range
python3 tests/fuzz/gen.py 1234        # print the program for a failing seed
```

Failing fuzz programs are kept in `build/fuzz/fail_SEED.c`.
