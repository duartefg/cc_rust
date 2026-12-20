# cc_rust

[![CI](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml/badge.svg)](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml)

A Rust-inspired C compiler written in pure C11, featuring a multi-stage IR pipeline (`AST` -> `HIR` -> `MIR`), `rustc`-style span diagnostics, compile-time ownership/borrow safety checks, automatic drop elaboration (`free()` insertion), and System V AMD64 (`x86_64`) assembly code generation.

## Architecture

- **Lexer & Token-Stream Preprocessor (`lexer.c`, `pp.c`):** Handles `#include`, `#define` (object & function-like macros), `#ifdef`/`#ifndef`/`#else`/`#endif`, and tracks macro expansion `Span` origins.
- **Arena Allocator & String Interner (`arena.c`):** Chunked bump-pointer memory management paired with FNV-1a string interning for $O(1)$ identifier equality.
- **Diagnostic Engine (`diag.c`):** `rustc`-style ANSI terminal diagnostics with underlined source snippets and macro expansion traces.
- **Recursive-Descent + Pratt Parser (`parser.c`):** Parses functions, structs, `typedef` aliases, fixed-size arrays, pointers, `for`/`while`/`if`/`else`/`switch`/`case` control flow with `break`/`continue`, char literals, hex literals, and full C operator precedence, including bitwise `& | ^ ~`, shifts `<< >>`, and every compound assignment (`+= -= *= /= %= &= |= ^= <<= >>=`).
- **HIR & Type Checker (`typeck.c`):** Resolves struct byte layouts and alignment, array-to-pointer decay, scoped symbol tables, and type safety, and rejects non-integer operands for `%`, bitwise operators, and shifts.
- **MIR CFG, Safety Checker & Drop Elaboration (`mir.c`):** Lowers functions into basic blocks (`BasicBlock`), turning `&&`/`||` into branches so they short-circuit, and runs forward dataflow analysis to catch:
  - Uninitialized variable reads
  - Dangling stack pointers (`return &local`)
  - Use-after-free & double-free
  - Use-after-move (`note: value moved here`)
  - Automatic `free()` insertion & conditional drop flags at scope exit
- **x86_64 Code Generator (`codegen.c`):** Emits System V AMD64 assembly (`.s`) and links native Linux binaries via `gcc`. Keeps `%rsp` 16-byte aligned at every call, passes the 7th and later arguments on the stack, and copies structs across their full size.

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

Compiles and runs the programs in `tests/`, checking their output. It also checks that call sites are 16-byte aligned by linking against a `gcc`-built harness, and that unsafe or ill-typed programs, such as a use-after-move or bitwise operators on `double`, are rejected at compile time. CI runs the same suite on every push.
