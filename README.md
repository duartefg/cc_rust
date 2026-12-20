# cc_rust

[![CI](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml/badge.svg)](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml)

A Rust-inspired C compiler written in pure C11, featuring a multi-stage IR pipeline (`AST` -> `HIR` -> `MIR`), `rustc`-style span diagnostics, compile-time ownership/borrow safety checks, automatic drop elaboration (`free()` insertion), and System V AMD64 (`x86_64`) assembly code generation.

## Architecture

- **Lexer & Token-Stream Preprocessor (`lexer.c`, `pp.c`):** Handles `#include`, `#define` (object & function-like macros), `#ifdef`/`#ifndef`/`#else`/`#endif`, and tracks macro expansion `Span` origins.
- **Arena Allocator & String Interner (`arena.c`):** Chunked bump-pointer memory management paired with FNV-1a string interning for $O(1)$ identifier equality.
- **Diagnostic Engine (`diag.c`):** `rustc`-style ANSI terminal diagnostics with underlined source snippets, macro expansion traces, error codes (`error[E0382]`), `= note:`/`= help:` footers, lint levels, and `--explain`.
- **Recursive-Descent + Pratt Parser (`parser.c`):** Parses functions, structs, `typedef` aliases, fixed-size arrays, pointers, `for`/`while`/`if`/`else` control flow, and operator precedence.
- **HIR & Type Checker (`typeck.c`):** Resolves struct byte layouts and alignment, array-to-pointer decay, scoped symbol tables, and type safety.
- **Lint Pass (`lint.c`):** Reachability and constant-evaluation lints over HIR: missing `return` (E0308), unreachable code, unused variables, dead functions, and compile-time overflow / division-by-zero / out-of-bounds detection.
- **MIR CFG, Safety Checker & Drop Elaboration (`mir.c`):** Lowers functions into basic blocks (`BasicBlock`) and runs forward dataflow analysis to catch:
  - Uninitialized variable reads (E0381)
  - Dangling stack pointers (`return &local`, E0515; `*out = &local`, E0597)
  - Use-after-free & double-free (E0382)
  - Use-after-move (E0382, `note: value moved here`)
  - Dead stores via backward liveness (`unused_assignments`)
  - Automatic `free()` insertion & conditional drop flags at scope exit
  - `assert` statements for array bounds checks
- **x86_64 Code Generator (`codegen.c`):** Emits System V AMD64 assembly (`.s`) and links native Linux binaries via `gcc`. Inserts Rust-style runtime checks that panic with exit status 101.

## rustc Feature Parity

`cc_rust` mirrors the checks and diagnostics of `rustc` (in a debug build) where they map onto C:

| rustc feature | cc_rust |
| --- | --- |
| Error codes + `rustc --explain` | `error[E0382]: ...`, `cc_rust --explain E0382` |
| `aborting due to N previous errors; M warnings emitted` | Same summary, plus `For more information about this error, try ...` |
| E0308 function may not return a value | Non-`void` function whose end is reachable (`main` excepted, as in C99) |
| Borrow-check family (E0381, E0382, E0515, E0597) | Uninitialized reads, use-after-move/free, double free, dangling stack pointers |
| `unused_variables` (and the `_x` opt-out) | Warn; `variable is assigned to, but never used` too |
| `unused_assignments` | Warn: `value assigned to x is never read` |
| `unreachable_code` | Warn after `return`/`break`/`continue`/`exit()`; `while (1)` diverges like `loop` |
| `dead_code` | Warn on functions unreachable from `main` |
| `overflowing_literals` (deny) | `literal out of range for int` |
| `arithmetic_overflow` (deny) | Constant `+ - *` overflow, `-INT_MIN`, shifts by >= 32 |
| `unconditional_panic` (deny) | Constant division by zero, constant out-of-bounds index on `T[N]` |
| `-A` / `-W` / `-D <lint>`, `-D warnings` | Same flags; lint names accept `-` or `_` |
| Runtime overflow panics (`-C overflow-checks`) | `attempt to add with overflow`, etc.; on by default, `-C overflow-checks=off` wraps |
| Runtime bounds checks | `index out of bounds: the len is 4 but the index is 4` |
| Division-by-zero panic | `attempt to divide by zero` instead of `SIGFPE` |

A panic looks like rustc's and exits with status 101:

```text
thread 'main' panicked at tests/panic_bounds.c:11:21:
index out of bounds: the len is 4 but the index is 4
```

Not covered: traits, generics, lifetimes, `enum`/`match` exhaustiveness, `Option`/`Result`, `&`/`&mut`
aliasing rules, and modules. These have no C equivalent in this compiler's source language.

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

# Lint levels and error explanations
./cc_rust tests/lint_warnings.c -D warnings        # warnings become errors
./cc_rust tests/lint_warnings.c -A unused-variables
./cc_rust --explain E0308

# Disable runtime overflow panics (bounds and division checks stay on)
./cc_rust tests/panic_overflow.c -C overflow-checks=off -o wraps
