# cc_rust

[![CI](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml/badge.svg)](https://github.com/duartefg/cc_rust/actions/workflows/ci.yml)

A Rust-inspired C compiler written in pure C11, featuring a multi-stage IR pipeline (`AST` -> `HIR` -> `MIR`), `rustc`-style span diagnostics, compile-time ownership/borrow safety checks, automatic drop elaboration (`free()` insertion), and System V AMD64 (`x86_64`) assembly code generation.

## Why C11?

The compiler is built with `-std=c11 -pedantic-errors -Wvla`: standard C11, without GNU extensions or variable-length arrays, so any construct outside the standard stops the build. It builds without warnings under both gcc and clang, and cc_rust is self-hosting (see below). Outside the C standard library it needs a little POSIX, all of it in `src/platform.c` behind the functions of `include/platform.h`: a thread to run the compiler on a large stack (see the nesting limit below), `isatty` for colored diagnostics, `stat` to tell files from directories in `#include` search, and `getpid` for the name of a temporary file. Porting the compiler to another system means writing that one file. The only attribute in the source is gcc's printf format check, behind a macro that other compilers skip.

- **Portable and dependency-free.** Building it needs only a C11 compiler with POSIX threads, and `make`. There is no runtime, package manager or LLVM, and C compilers exist for nearly every platform. A compiler that implements Rust-style safety is itself written in a language that has none, so it relies on its own discipline instead: the AST, HIR and MIR each live in their own arena and are freed in one step, short-lived analysis tables are paired `malloc`/`free`, and the build runs under AddressSanitizer and UBSan, so a leak or overrun in the compiler fails the test suite.
- **C11 features the code depends on.** These won't compile as C99:
  - *anonymous unions* hold the per-kind payload of every AST, HIR and MIR node (`expr->binary.lhs` instead of `expr->u.binary.lhs`);
  - `_Alignof` and `max_align_t` let the arena allocator (`arena.h`) align every object correctly, so its allocations are not undefined behavior.
- **Same language as its input, and self-hosting.** The compiler is written in the C it compiles, so its own source is a constant reference for the semantics it implements (struct layout, integer promotions, the varargs ABI). `make self` has the gcc-built cc_rust compile cc_rust (stage 2), and that compiler compile it again (stage 3): the two write identical assembly, file for file. `make self-test` runs the whole test suite with the stage 2 compiler, and on the real programs of [Status](#status), SQLite included, it writes the same assembly and messages as the gcc build, at about half its speed (cc_rust optimizes less than gcc `-O2`). cc_rust's own source passes all of its safety checks, with its files checked together (`make self-check`, part of `make test`). The self-built compilers are compiled with the checks on, all files in one run, so they have the `free()` calls and drop flags that cc_rust inserts. They pass the suite and Valgrind, and stage 2 and stage 3 are still identical. It also compiles programs that include glibc's `<stdio.h>`, `<stdlib.h>`, `<string.h>`, `<stdint.h>`, `<ctype.h>`, `<math.h>`, `<unistd.h>`, `<signal.h>`, `<sys/socket.h>`, `<pthread.h>`, `<stdatomic.h>`, `<complex.h>`, `<tgmath.h>` and nearly all others with its own preprocessor (see [Status](#status)).

What `-std=c11` does *not* mean: the language the compiler **accepts** is most of C11, with the GNU extensions that glibc and common programs use, but not all of it. The main gaps are variable-length arrays, computing with `__float128`, `long double _Complex` and vector values (they can only be declared), `asm goto`, and attributes it cannot honor, such as `cleanup`, which are errors rather than ignored.

## Status

cc_rust compiles real C programs unmodified, with the system's own headers:

| Program | What was checked |
|---|---|
| [SQLite 3.55](https://sqlite.org) (amalgamation: `sqlite3.c`, 277,000 lines, and the `sqlite3` shell) | Builds a shell that gives the same output as gcc's build on a workload of joins, window functions, recursive queries, JSON, triggers and transactions, and on 6,000 generated statements, and writes a byte-identical database file; also built with SQLite's internal assertions on (`SQLITE_DEBUG`), and without its 128-bit multiplication (`SQLITE_DISABLE_INTRINSIC`) |
| [Lua 5.5](https://github.com/lua/lua) (33 files) | Builds an interpreter, including the `&&label` jump table of its main loop, that passes the 25 files of Lua's test suite that run without its internal test library, with the same results as gcc's build. 33 of its 39 files, test libraries included, pass the safety checks; the other 6 need `--no-safety` |
| [zlib](https://github.com/madler/zlib), [bzip2](https://gitlab.com/bzip2/bzip2) | `minigzip` and `bzip2` compress to byte-identical files as gcc's builds, at several levels, and decompress them; zlib's `example` and `infcover` tests pass, and bzip2's sample files decompress to the reference |
| [lz4](https://github.com/lz4/lz4) (library and the `lz4` command-line tool) | Its 6 example programs give byte-identical compressed files as gcc's builds, and round-trip. The `lz4` tool writes byte-identical files to gcc's build for text, binary, random and empty inputs at 10 settings (levels, block sizes, checksums, legacy format), and each decompresses the other's |
| [mujs](https://codeberg.org/ccxvii/mujs) | The JavaScript interpreter gives the same output as gcc's build on a script of closures, prototypes, regular expressions, JSON, dates, sorting and number formatting |
| [picohttpparser](https://github.com/h2o/picohttpparser) | Its 305 test assertions pass |
| [tinyexpr](https://github.com/codeplea/tinyexpr) | All 10,118 checks of its smoke test pass, clean under Valgrind; the test program passes the safety checks, and the library compiles with `--no-safety` |
| [cJSON](https://github.com/DaveGamble/cJSON) | All 21 of its unit test programs (Unity) give the same results as gcc's build |
| [inih](https://github.com/benhoyt/inih) | 17 configurations of its test suite match gcc's output and run clean under Valgrind |
| [sds](https://github.com/antirez/sds), [tiny-AES-c](https://github.com/kokke/tiny-AES-c), [jsmn](https://github.com/zserge/jsmn), [parson](https://github.com/kgabis/parson) | Their test programs match gcc's output |
| [crypto-algorithms](https://github.com/B-Con/crypto-algorithms), [optparse](https://github.com/skeeto/optparse), [genann](https://github.com/codeplea/genann), [c4](https://github.com/rswier/c4), [linenoise](https://github.com/antirez/linenoise), [kilo](https://github.com/antirez/kilo), [microui](https://github.com/rxi/microui), [tiny-regex-c](https://github.com/kokke/tiny-regex-c), readline's examples | Compile |

Of the 154 files of these programs that gcc compiles, 108 pass every safety check and 41 more compile with `--no-safety`. The checks stop at real bugs, such as an unchecked `malloc` result, and at patterns they cannot yet prove safe. In Lua those are two mutable pointers into the garbage collector's state at once, a variable that a loop sets before every use in ways the checks cannot follow, and a global function pointer they cannot tell is set. Elsewhere they are mostly pointers that may be null where the program knows they are not, such as SQLite's global configuration of function pointers. Five files are rejected: tiny-regex-c's tests cast a pointer to `int` and use a variable-length array, and [tinyexpr](https://github.com/codeplea/tinyexpr)'s three files store function pointers in `void *` without a cast, which C does not allow.

Of the 677 headers in `/usr/include` that gcc accepts in a test program, cc_rust compiles 673. The three it does not are `numa.h`, `msgpack.h` and `lirc_driver.h`; `xxh3.h` compiles with `--no-safety`, as its `XXH_alignedMalloc` returns a pointer into the middle of memory from `malloc`, which the checks would free.

## What the checks do not cover

A program that passes the checks has none of the errors they look for on the paths they follow, given these assumptions. Each one can let a bug through:

- **Bounds.** Indexes and pointer arithmetic are not checked: `a[i]` with `i` out of range is accepted.
- **Null from elsewhere.** Only `malloc`, `calloc` and `realloc` results, those of the file's allocators that may return null, and global pointers, may be null to the checker. Pointers from parameters, from other functions (`strchr`, `getenv`, `fopen`, `strdup`), and loaded from memory are trusted not to be.
- **Integers cast to pointers** are trusted, as a pointer from another file is.
- **Other files.** A function that is only declared, and not defined in one of the files checked together, is assumed to keep any non-`const` pointer it gets, but not a pointer into the middle of owned memory (`write_all(buf + n, len)`). A file that defines `main` is taken to be the whole program: no other file calls its functions or sets its global variables, apart from the files checked together with it, whose uses of them are followed. Give all of a program's files in one run to have them checked together (`cc_rust main.c list.c -o prog`).
- **Library functions** are known by name: which arguments they keep or return, and that they free nothing and run no code of the program unless they get a function pointer. The exceptions are known too: `raise`, `kill` and `fork` may run handlers, and once the file makes a stream of its own functions (`fopencookie`) any stdio call may run them. A library function the checker does not know is treated as unknown code. `strtok(NULL, ...)` is not known to point into the string an earlier call got.
- **`setjmp` and `longjmp`.** A second return from `setjmp` is not followed: freeing memory and then calling a function that jumps back to code that frees it again is not caught.
- **Inline assembly** is assumed to read its inputs, write its outputs and do nothing else: not to call functions or free memory.
- **Threads and signal handlers** that run while a function runs are not considered.

## Metrics

Measured on an Intel Core i9-13900K, against gcc 16.2 and clang 23.1, on Linux x86-64. cc_rust was built with `-O2` and without sanitizers (`make` builds it with AddressSanitizer and UBSan, which is about 3 times slower). Each figure is the best of 3 runs.

**Compiling Lua 5.5** (33 files, one at a time, to object files):

| Compiler | Time | Peak memory for `lvm.c` |
|---|---:|---:|
| cc_rust | 1.64 s | 579 MB |
| cc_rust `--no-safety` | 0.59 s | 184 MB |
| gcc `-O0` | 1.09 s | 69 MB |
| gcc `-O2` | 3.81 s | 92 MB |
| clang `-O0` | 0.61 s | 97 MB |
| clang `-O2` | 1.83 s | 112 MB |

Without the safety checks, cc_rust compiles as fast as clang `-O0`. The checks are whole-function dataflow analyses, so their cost grows with the size of a function more than with the size of a file: `luaV_execute`, the interpreter's loop of 1,249 basic blocks and 6,000 variables, takes 1.0 s of the 1.64 s, and Lua's other 32 files take 0.4 s together. cc_rust's time includes the second compile, with `--no-safety`, of the 5 Lua files the checks reject.

**Compiling SQLite's amalgamation** (`sqlite3.c`, 277,000 lines after preprocessing to 9.8 MB, one file, with `-DSQLITE_DISABLE_INTRINSIC`):

| Compiler | Time | Peak memory |
|---|---:|---:|
| cc_rust | 15.5 s | 1.3 GB |
| cc_rust `--no-safety` | 1.4 s | 590 MB |
| gcc `-O0` | 2.0 s | 303 MB |
| gcc `-O2` | 15.7 s | 355 MB |
| clang `-O0` | 0.5 s | 177 MB |
| clang `-O2` | 7.1 s | 211 MB |

With the checks, cc_rust stops at the 101 errors they report and takes as long as gcc `-O2`.

**Running the Lua it builds** (small scripts: recursive calls, table loops and hashing, string formatting and pattern matching, sorting):

| Benchmark | cc_rust | gcc `-O0` | gcc `-O2` | clang `-O0` | clang `-O2` |
|---|---:|---:|---:|---:|---:|
| `fib(32)` | 180 ms | 136 ms | 78 ms | 151 ms | 74 ms |
| tables | 519 ms | 359 ms | 224 ms | 369 ms | 221 ms |
| strings | 221 ms | 179 ms | 101 ms | 177 ms | 106 ms |
| sort | 583 ms | 434 ms | 232 ms | 409 ms | 224 ms |
| binary size | 615 KB | 425 KB | 332 KB | 429 KB | 335 KB |

cc_rust's code runs 1.2 to 1.45 times as long as gcc `-O0`'s, and 2.2 to 2.6 times as long as `-O2`'s. It does no optimization beyond folding constants, using constants and comparisons directly in instructions, and keeping short-lived values in registers: other variables live in memory.

**The compiler itself:** 24,800 lines of C11 (`src/` and `include/`): the safety checks and MIR lowering 6,600 (`mir.c`) plus 740 (`freed.c`), the type checker 6,100, the parser 3,000, code generation 2,400 and the preprocessor 1,800. It is tested by 71 programs compared with gcc, 197 programs that must be rejected with exact diagnostics, 70 that must be accepted, the system-header and preprocessor comparisons, and generated programs (random expressions, initializers, bit-fields, ownership and struct-passing ABI tests).

## Architecture

```
  input.c
     │  pp.c, lexer.c      preprocess and tokenize, keeping source spans
     ▼
  tokens
     │  parser.c           Pratt parser
     ▼
  AST
     │  typeck.c           types, layouts, implicit conversions made explicit
     ▼
  HIR
     │  mir.c              lower to a control-flow graph of basic blocks
     ▼
  MIR ──▶ safety & borrow checker ──▶ errors (compilation stops here)
     │
     │  mir.c              drop elaboration: insert free() at scope exit
     ▼
  MIR (with drops)
     │  codegen.c          System V x86-64 assembly
     ▼
  out.s ──▶ gcc (assemble + link) ──▶ native binary
```

| Stage | File | Input → Output | What it does |
|---|---|---|---|
| Preprocessor | `src/pp.c` | tokens → tokens | `#include` with system search paths, macros with `#`, `##` and `...`, `#if` expressions; built-in `<stddef.h>`, `<stdarg.h>`, `<float.h>` |
| Lexer | `src/lexer.c` | text → tokens | tracks source spans for diagnostics |
| Parser | `src/parser.c` | tokens → AST | C declarators, Pratt expression parser, `typedef`s, `...`, `va_arg` |
| Type checker | `src/typeck.c` | AST → HIR | types, struct layouts, numeric and `const` conversions, variadic promotion |
| MIR lowering | `src/mir.c` | HIR → MIR | basic blocks, short-circuit `&&`, `\|\|` and `?:` |
| Safety & borrow checker | `src/mir.c` | MIR → errors | init/move/free/dangling checks, per-field ownership, shared and mutable borrows |
| Freed members | `src/freed.c` | MIR → errors | uses of memory freed through a member of the caller's struct, also in called functions |
| Drop elaboration | `src/mir.c` | MIR → MIR | inserts `free()` at scope exit, with runtime drop flags where ownership differs by path |
| Simplification | `src/opt.c` | MIR → MIR | after the checks: calculates constant expressions, drops unused values |
| Code generation | `src/codegen.c` | MIR → x86-64 assembly | System V calling convention, SSE floating point, variadic register save area |
| Driver | `src/main.c` | command line → binary | parses options, runs the stages, assembles and links with `gcc` |
| Support | `src/arena.c`, `src/diag.c` | — | arena allocation and string interning; `rustc`-style diagnostics |

### Stage details

- **Lexer & Token-Stream Preprocessor (`lexer.c`, `pp.c`):** A C11 preprocessor that reads glibc's headers unmodified, and tracks macro expansion `Span` origins for diagnostics.
  - Macros: object-like and function-like, `#` and `##` (with placemarkers for empty arguments), `...` and `__VA_ARGS__`, GNU `args...` and `, ## __VA_ARGS__`. Expansion follows the standard's rescanning rules, using hidesets (Prosser's algorithm): arguments are expanded before substitution, except next to `#` and `##`, and a macro is never expanded inside its own expansion. `tests/pp/expansion.c` checks the C11 examples and corner cases token for token against `gcc -E`.
  - Conditionals: `#if`/`#elif` evaluate integer expressions with `intmax_t`/`uintmax_t` arithmetic, `defined`, character constants, short-circuit `&&`, `||` and `?:` (`1 || 1/0` is fine), and `__has_include`. Also `#ifdef`, `#ifndef`, `#else` and `#endif`, with errors for unterminated or unmatched ones.
  - `#include "..."` searches the including file's directory first; then `"..."` and `<...>` search the `-I` directories, the compiler's own headers, `/usr/local/include`, `/usr/include/x86_64-linux-gnu` (where it exists) and `/usr/include`. `#include_next`, `#include MACRO` and `#pragma once` work. The compiler provides the headers that come with gcc rather than with the C library: `<stddef.h>`, `<stdarg.h>`, `<stdbool.h>`, `<float.h>`, `<iso646.h>` and `<stdnoreturn.h>` (`src/builtin_headers.c`).
  - Like clang, cc_rust claims to be GCC 4.2.1 (`__GNUC__` 4, `__GNUC_MINOR__` 2, `__GNUC_PATCHLEVEL__` 1), so glibc's headers and programs use the GNU extensions it supports: attributes, built-ins, statement expressions, labels as values and so on. Lua's interpreter, for one, then dispatches through its table of label addresses, and its `l_noret` functions are known not to return. A header that defines `__attribute__` as nothing for compilers other than gcc is ignored there, so that `packed` and `aligned` keep working; a program that does the same gets a warning. It predefines `__STDC__`, `__STDC_VERSION__` (`201112L`), `__x86_64__`, `__linux__`, `__LP64__`, the `__SIZEOF_*__` and `__*_MAX__` macros and `__CC_RUST__`, plus `__FILE__`, `__LINE__`, `__COUNTER__`, `__DATE__` and `__TIME__`.
  - `#error`, `#warning`, `#line` (and gcc's `# 12 "file"` line markers) and `_Pragma` are supported; `#pragma` is ignored except `once` and `pack`. `#pragma pack(N)` (also with `push`, `pop`, names, and as `_Pragma("pack(1)")`) lays out structs as gcc does: the value at a struct's `}` caps the alignment of all its members, also `aligned` ones, and bit-fields may then cross the boundaries of their type.
- **Arena Allocator & String Interner (`arena.c`):** Chunked bump-pointer memory management paired with FNV-1a string interning for $O(1)$ identifier equality.
- **Diagnostic Engine (`diag.c`):** `rustc`-style ANSI terminal diagnostics with underlined source snippets and macro expansion traces.
- **Recursive-Descent + Pratt Parser (`parser.c`):** Parses functions, structs, `typedef` aliases, `_Bool` (`bool` with `<stdbool.h>`), the integer types `char`, `short`, `int` and `long` (`long long` is the same 64-bit type, except to `_Generic`), each `signed` or `unsigned`, with their specifiers in any order (`unsigned long int`, `long unsigned`), fixed-size arrays (sized by any constant expression, such as `char buf[2 * sizeof(long)]`), pointers, `for`/`while`/`do`/`if`/`else`/`switch`/`case` control flow with `break`/`continue` (a `case` may also be inside a statement of its `switch`, as in Duff's device, and declarations may come before the first `case`; a statement there, which would never run, is an error), char and string literals with every C escape (`\x` hex and octal included), adjacent string literals joined into one (`"%" PRId64`), lines continued with `\` (also inside a string or name), integer literals with `u`/`l`/`ul`/`ll` suffixes (any other suffix is an error), explicit casts `(T)expr`, `sizeof(T)` / `sizeof expr`, `offsetof` (`__builtin_offsetof`, also with nested designators like `in[1].d`), global variables, and full C operator precedence, including prefix and postfix `++`/`--`, the comma operator, bitwise `& | ^ ~`, shifts `<< >>`, and every compound assignment (`+= -= *= /= %= &= |= ^= <<= >>=`). Variadic functions can be declared, defined, and called (`int printf(const char *fmt, ...)`), with built-in `va_list`, `va_start`, `va_arg`, `va_end`, and `va_copy`; `#include <stdarg.h>` is accepted but not required.
  - Declarations use C's full declarator syntax, so `int *(*fp)(char)`, `char (*row)[4]` and `void (*handlers[3])(int)` parse as in C, and one declaration can declare several names (`int a = 1, *p, buf[8];`), at file scope and in functions. Parameters can be unnamed in prototypes (`int f(int, char *);`), and array or function parameters become pointers (`char s[20]` is `char *s`). A `static` local keeps its value between calls: it is a global variable, with a constant initializer, that only its block can name. A `typedef` inside a function lasts until the end of its block, and a variable or parameter of the same name hides it there, as in C. `extern int count;` and prototypes such as `int helper(int);` name a global variable or a function in that block.
  - `extern`, `static`, `union`, and struct or union definitions inside another declaration (`typedef struct { ... } T;`, `struct Outer { struct Inner { ... } in; };`, `struct T;` forward declarations). A struct that is never defined can still be pointed to; using its size or members is an error (``struct T` is an incomplete type``). A struct or union defined in a block is a new type, which hides one of the same name from enclosing scopes until the block ends; messages name it with its line (`struct Pt (line 15)`).
  - GNU extensions found in glibc headers: `__attribute__((packed))` and `aligned(N)` lay out structs, members, typedefs and variables as gcc does, and `packed` shrinks an enum. `aligned` is an error on functions, parameters, enums and pointers in the middle of a declarator. `mode(QI)`, `HI`, `SI`, `DI`, `word`, `SF` and `DF` give the integer or floating type of that size (`TI`, `TF` and vector modes such as `V4SF` are below); attributes that change a type in ways not supported (`ms_struct`, `scalar_storage_order`, ...) are errors, and the rest are skipped. `cleanup` is an error too, since its function would not be called. `weak` on a function or global variable makes its symbol weak: another file's definition replaces it, and one that is only declared may be missing, its address then null (so `if (hook) hook();` links). gcc's error for a `static` one is kept. `section("name")` puts a function or global variable (also a `static` local) in that section, with gcc's flags: code, read-only data (`const` without addresses in it), writable data, or zero-filled for a `.bss` name; the linker's `__start_name` and `__stop_name` then bracket a table gathered there, as in a registry of commands or tests. Putting code and data, or read-only and writable data, in one section is an error, as in gcc. `alias("target")` makes a function or variable another name for a definition in the same file (also `weak`, and through other aliases): to the safety checks it is the target, so a call of it is checked as one of the target, and a variable and its alias are one variable. `constructor` and `destructor` (with an optional priority) make a function run before `main`, or after it returns, in gcc's order: they put its address in `.init_array` or `.fini_array`. `transparent_union` on a union, after its `}` or after a typedef's name as in glibc's `<sys/socket.h>`, lets a parameter of that union take a value of any member's type (or a null pointer constant), passed as the first member, as gcc does; its members must all be pointers or integers of one size. `T name[0]` members are accepted. `__asm__("name")` after a function declaration sets the symbol it links to, as glibc does to map `scanf` to `__isoc23_scanf`. `restrict`, `__restrict`, `inline`, `volatile` and `__extension__` are accepted; volatile accesses already go to memory, as every access does. `__builtin_va_list` is `va_list`.
  - `_Alignas(N)` and `_Alignas(T)` (`alignas` in `<stdalign.h>`) work as `aligned`, and `_Alignof(T)` (also `alignof`, `__alignof__`, and on an expression) gives a type's alignment, as gcc does. C23 attributes `[[...]]` are read where `__attribute__` is: `[[gnu::packed]]` and the other `gnu::` ones mean the same, `[[noreturn]]` too, and the rest (`deprecated`, `nodiscard`, `maybe_unused`, `fallthrough`, ...) are skipped.
  - `_Static_assert(cond, "message")` (also `static_assert`, and without the message as in C23) works at file scope, in blocks and among struct members: a condition that is 0 is an error that shows the message, and one that is not a constant is an error too.
  - `__builtin_unreachable()` and `__builtin_trap()` call `abort()`, so a path that reaches one ends there, also for the null and ownership checks (`if (!p) __builtin_unreachable();` leaves `p` non-null). `__builtin_expect(e, c)` is `e`, and a null check inside it counts as one in a plain `if` (`if (__builtin_expect(!!(p && q), 1))`). `__builtin_constant_p(e)` is 1 when `e` is an integer constant, and `__builtin_ia32_pause()` is the `pause` instruction. In `#if`, `__has_builtin(name)` is 1 for these, the ones below, `__builtin_offsetof` and `__builtin_va_list`, and 0 for the rest.
  - gcc's built-ins for numbers, which glibc's `<math.h>` and `<stdbit.h>` use when the compiler is gcc: `__builtin_huge_val`, `__builtin_inf`, `__builtin_nan("")` and `__builtin_nans` (`HUGE_VAL`, `INFINITY`, `NAN`, `SNAN`, also with an `f`), `__builtin_signbit` (with gcc's values: 1, or the sign bit of a `float`), `__builtin_isgreater` and the other comparisons that are false for a NaN, `__builtin_clz`, `ctz`, `popcount`, `ffs` and `parity` (with `l` and `ll`), which call libgcc as gcc does for processors without `lzcnt` and `popcnt`, `__builtin_bswap16`/`32`/`64`, and `__builtin_prefetch`. They fold when their arguments are constants. A signaling `float` NaN (`__builtin_nansf`) comes out quiet. The built-in forms of library functions (`__builtin_memcpy`, `__builtin_memmove`, `__builtin_floor`, ...) call the function, which the program must declare, as its header does: to the safety checks `__builtin_free(p)` is `free(p)`.
  - `__has_attribute(name)` is 1 for the attributes cc_rust honors, and for the hints it may ignore without changing what the program does (`nonnull`, `format`, `fallthrough`, ...); it is 0 for those it refuses (`vector_size`, `cleanup`) and for those it would ignore wrongly (`ifunc`, ...), so headers take their fallbacks. `__has_feature` and `__has_extension` are 1 for the C11 features (`c_generic_selections`, `c_static_assert`, ...).
  - Inline assembly in functions, `__asm__ [volatile] ("text" : outputs : inputs : clobbers)` (also `asm`), in gcc's AT&T syntax. Operands go in a register the compiler picks (`r`, `q`, `g`), a named one (`a`, `b`, `c`, `d`, `S`, `D`), memory (`m`) or a constant (`i`, `n`, `"ri"` when it is one), and an input can share an output's register (`"0"`). The text can use `%0`, `%[name]`, the size modifiers `%b`, `%h`, `%w`, `%k`, `%q`, `%c` for a bare constant, `%%` and `%=`. Callee-saved registers the assembly uses or clobbers are saved around it. For the safety checks it is a call that reads its inputs, writes its outputs and frees nothing. `asm goto`, SSE and x87 operands (`x`, `t`), flag outputs (`=@cc`) and `asm` at file scope are not supported.
  - Atomics: gcc's `__atomic_*` built-ins (`__atomic_load_n`, `__atomic_compare_exchange_n`, `__atomic_fetch_add`, `__atomic_test_and_set`, `__atomic_thread_fence` and the rest, also the generic `__atomic_load(p, &ret, order)` forms) and the older `__sync_*` ones work on values of 1, 2, 4 or 8 bytes, with the `__ATOMIC_*` orders and `__GCC_ATOMIC_*` macros. They become `lock` instructions, `xchg` or a `cmpxchg` loop, which order memory as `__ATOMIC_SEQ_CST` does, whatever order is asked for. As in gcc, adding to a pointer this way counts bytes. `_Atomic` (a qualifier, or `_Atomic(T)`) works on integers and pointers: `x = v`, `x += v`, `x |= v` and `x++` on one are atomic, a pointer steps by elements, and a read is a plain load, which is atomic on x86-64. `*=` and the other operators are not supported on them, and an `_Atomic` `float` or `double` can be read but not assigned to. `<stdatomic.h>` is built in, with the `atomic_*` types, the generic functions and `atomic_flag`. To the safety checks, an atomic built-in reads and writes through its pointers, so they need a null check, and borrows them; a pointer value it stores is given away, as storing it through a pointer would.
  - `__thread`, `_Thread_local` and `thread_local` give each thread its own copy of a global variable, also of a `static` local, in `.tdata` or `.tbss`. They are reached through the thread pointer (`%fs`) in the initial-exec model, which also works for a variable defined in a shared library, such as one an `extern __thread` declaration in a header names. Every declaration of one must say it, and its address is not a constant, so it cannot initialize a global.
  - Complex numbers: `float _Complex` and `double _Complex` (`complex` and `I` in `<complex.h>`), imaginary constants such as `2.0i` and `1.5fi`, gcc's `__real__`, `__imag__` and `__builtin_complex` (and so `CMPLX`), and `~z` for the conjugate. They have `+ - * /`, `==` and `!=`, the compound assignments, and conversions to and from real numbers; one is true if either part is nonzero. A real operand stays real, so `z * 2.0` multiplies each part by 2; multiplying two complex numbers, or dividing by one, calls libgcc's `__muldc3` or `__divdc3` (`__mulsc3`/`__divsc3` for `float`), as gcc does, which handles infinities and NaNs. Constants fold at compile time, also in global initializers. A complex value is laid out and passed to functions as a struct of its two parts, which is the System V ABI's rule for them, so `<complex.h>`'s functions in libm can be called. `<tgmath.h>` is built in, made with `_Generic`, since glibc's needs gcc's built-ins. Integer complex types (`_Complex int`, `2i`) are not supported, and `long double _Complex` can only be declared, as the ABI returns it in two x87 registers. The sign of a zero or a NaN may differ from gcc's where gcc simplifies an expression at compile time, as in `z / -conj(x)`.
  - `long double` is x87 extended precision (64-bit significand), with gcc's size and alignment (16 bytes): every arithmetic operator and comparison, conversions to and from the other integer and floating types (`__int128` through libgcc's `__floattixf` and `__fixxfti`), `L`-suffixed constants, conditions, globals, struct members, arrays, and arguments and results, passed as gcc passes them (in memory, and returned in `%st(0)`), also through `...` and `va_arg`. Each operation loads its operands onto the x87 register stack and stores the result, so nothing is left there between statements. Constants are folded in full precision, also in global initializers; `__builtin_infl`, `__builtin_nanl` and `signbit` work on it. Generated programs of random `long double` expressions and constants give the same bits as gcc's.
  - `__float128` (also spelled `_Float128`) can be declared in the same way, with gcc's size and alignment (16 bytes): typedefs, struct members, pointers and prototypes compile, and `&q.x` of such a member works. A `__float128` value, variable or constant (`1.0q`, `1.0f128`) is an error for now, as is passing or returning by value a struct with one inside, which the ABI passes differently from every other type.
  - 128-bit integers (`__int128`, `unsigned __int128`, gcc's `__int128_t` and `__uint128_t`, `mode(TI)`) are values like other integers, which outrank `long long` in arithmetic: every operator, comparisons, conversions to and from the other integer and floating types, conditions, globals, struct members, arrays, and arguments and results, passed as gcc passes them (in two registers, or 16-aligned on the stack). Addition, subtraction and the bitwise operators work on the two 64-bit halves; multiplication, division, shifts and floating-point conversions call libgcc's helpers (`__multi3`, `__divti3`, `__ashlti3`, `__floattidf`, ...), as gcc does. Not yet: a `switch` on one, an `__int128` bit-field, and constant expressions of it, so a global's value must be another integer converted to it (`__int128 n = -5;`). Generated programs of random `__int128` expressions give the same results as gcc's.
  - Vectors (`__attribute__((vector_size(16)))`, and vector modes such as `mode(V4SF)`) can be declared in the same way, with gcc's sizes and layout: a vector is aligned to its size in a struct, as both gcc and clang place it (gcc's `_Alignof` says 16 for a larger one). glibc's `<bits/link.h>` and libyuv declare them so. Their values, and structs with one inside passed by value, are errors for now. `sizeof` and `_Alignof` of an expression of any of these types work, as its value is not computed.
  - Function pointers work as in C: `f`, `&f` and `*f` all give a function's address, and `fp(x)`, `(*fp)(x)`, `s->handler(x)` and `table[i](x)` call through one, with the same calling convention as a call by name, so libc can call back (`qsort`, `signal`, `pthread_create`). The types must match, including `const` behind pointers, because it decides whether an argument is lent or given away: a `void (int *)` function is not a `void (*)(const int *)`. A function pointer converts to `void *` without a cast, as gcc and clang allow and `dlsym` needs: tinyexpr keeps its functions in a table of `const void *`, and compares them with `==`. Going back from `void *`, or converting between function pointer types, needs a cast, since otherwise `void *erased = take; void (*lend)(const int *) = erased;` would make a function that frees its argument look like one that borrows it.
  - Bit-fields are laid out exactly as gcc does on x86-64 (checked against gcc on hundreds of random structs), so structs like glibc's `FILE` have the right size. They can be read, written and initialized like other members; a store touches only the bytes that hold the field. In arithmetic, a bit-field of up to 31 bits is an `int`, as in gcc. `&s.bits` and `sizeof s.bits` are errors, as C requires.
- **HIR & Type Checker (`typeck.c`):** Resolves struct byte layouts and alignment, array-to-pointer decay, scoped symbol tables, and type safety, and rejects non-integer operands for `%`, bitwise operators, and shifts. Pointers are truth values, as in C: `!p`, `p && q` and `p || q` are allowed. C's implicit numeric conversions (mixed integer/`float`/`double` arithmetic, assignments, arguments, and returns) become explicit cast nodes visible in `--emit-hir`.
  - Integers follow C's rules on x86-64 (LP64): `short` is 16 bits, `int` 32, `long` 64, and plain `char` is signed. The integer promotions turn `char` and `short` (signed or not) into `int`, and the usual arithmetic conversions pick the common type, so `-1 < 0u` is false, `-1 < 0UL` is false, and `-1L < 1u` is true. Shifts take the promoted left operand's type. An integer literal gets the first type its value fits in, as in C: `2147483648` is a `long`, `0xFFFFFFFF` an `unsigned int`, and `10u` an `unsigned int`. A character constant is an `int`, so `'\xff'` is -1. Unsigned arithmetic wraps; division, `%`, `>>` and comparisons are unsigned when the operand type is.
  - `__func__` (and gcc's `__FUNCTION__` and `__PRETTY_FUNCTION__`) is the name of the function it is in, so `assert` from `<assert.h>` works.
  - Pointers into the same array can be subtracted (`end - s` counts elements, as a `long`) and ordered (`p < end`). Both must have the same type, though one side of `<` can be `void *`.
  - A value converted to `_Bool` becomes 0 or 1, by comparing it with zero: `(_Bool)256` and `(_Bool)0.5` are 1. A pointer converts too, to whether it is non-null (`bool ok = p;`), without being moved. In arithmetic, a `_Bool` is an `int`.
  - Explicit casts convert between numeric types (`(int)3.9`, `(char)300`), between pointer types (`(char *)&word`, `(int *)malloc(n * sizeof(int))`, `(T *)arr`), and `(T *)0` is the null pointer. A pointer cast is an ordinary copy to the safety checker: ownership moves with it, it stays possibly null, and a cast to `const T *` is a shared borrow. `(void)expr` discards a value. A cast may drop `const`, as in `free((void *)name)`; the result still borrows from what the `const` pointer did, but whether it writes to memory that others only read is up to you. Without a cast, dropping `const` is an error. An integer cast to a pointer, like `(char *)addr` or `(void *)-1`, is trusted as a pointer from another file is; a constant `0` is null. Pointers to integers narrower than 64 bits, floating-point numbers to pointers, and structs are errors. `(uintptr_t)p` gives the address and leaves `p` usable. If the file also casts integers to pointers, which may lead to a `free()` of that address, `p` is no longer freed automatically; in constants, `(size_t)&((struct S *)0)->m` works as well. Integer constants can be cast to function pointers, for `<signal.h>`'s `SIG_IGN` and `SIG_ERR`.
  - Global variables (`int count;`, `double rate = 1.0 / 3;`, `const char *name = "cc";`, `int table[64];`, `struct Point origin;`) are visible from their declaration to the end of the file, as in C, and locals can shadow them. Their initializers are folded at compile time: numbers, `sizeof`, casts and arithmetic on those, and for pointers `0`, a string literal, or an address (`add`, `&count`, `&table[2]`, `table + 1`). Initialized globals go in `.data`, the rest in `.bss` (zero-filled). `static` globals and functions are not exported (no `.globl`). `extern int x;` declares a global defined elsewhere, such as libc's `stdout`, or later in the same file, and `extern int x[];` an array of unknown length: it can be used, but has no `sizeof` until a declaration gives the length. A function may be declared any number of times with the same type, also through a typedef (`typedef int binary_fn(int, int); binary_fn add;`), and a typedef repeated with the same type. A conflicting redeclaration is an error, and so is a second definition with a value. Declarations without one (`int x;`, a tentative definition) may be repeated before or after the one that gives it, as in C; without any, the variable is zero.
  - `_Generic(x, int: a, char *: b, default: c)` picks a value by the type of `x`. The values that are not picked are not type-checked, so they may be wrong for that type, which gcc does not accept.
  - `typeof` (also `__typeof__`) gives the type of an expression, which is not evaluated, or of a type name. In a prototype, it cannot refer to an earlier parameter.
  - Statement expressions, `({ int t = f(x); t * t; })`, are blocks with a value: that of their last statement. Their variables are gone after it, and the safety checker treats them like those of any block. With `__typeof__`, macros such as the Linux kernel's `container_of` and `max` work.
  - Initializer lists work as in C, for locals and globals: `int a[] = {1, 2, 3};`, `struct Point p = {.y = 2};`, `const char *names[N] = {[RED] = "red"};`, `char s[] = "text";`, with nested lists, designators that go several levels deep (`.from.y = 1`, `[2].x = 3`), left-out inner braces and later values that override earlier ones. Everything a list does not mention is zero. A list with too many values, or a string too long for its array, is an error. `(struct Point){1, 2}` and `(int[]){1, 2, 3}` make a variable without a name, which lives until the end of the enclosing block, or for the whole program outside of functions. A `long double` and a flexible array member cannot be initialized, and GNU ranges (`[0 ... 9] = 1`) are not supported. To the safety checker, pointers a list leaves out are null, and the ones it sets are moved or borrowed as in an assignment.
  - Union members share their memory, so the safety checker does not track pointers stored in them: storing an owned pointer in a union hands ownership over, as storing it through a pointer does, and it is not freed automatically.
  - Anonymous struct and union members (`struct Value { int kind; union { long i; double d; }; };`) are used as if their members belonged to the outer struct: `v.i`, `offsetof(struct Value, d)`. A struct can end in a flexible array member (`char text[];`), which adds nothing to its size and reaches into the memory allocated after it.
  - Members of a `const` struct are `const` too, so nothing can be written through a `const struct S *`, and a struct with a `const` member cannot be assigned as a whole.
  - Enums (`enum Color { RED, GREEN = 5, BLUE };`, anonymous ones, and `typedef enum { ... } T;`) have gcc's types: enumerators are `int` constants, and the enum itself is `unsigned int`, or `int` if a value is negative, or a 64-bit type when a value does not fit in 32 bits. Enumerators can be used in any constant expression, and an enum defined in a block is local to it. `enum T` cannot be used before its definition.
  - `case` labels take any integer constant expression (`case RED:`, `case FLAG_A | FLAG_B:`). Two labels with the same value are an error.
  - `cond ? a : b` evaluates only the chosen arm. Both arms are converted to a common type, and an owned pointer moves out of the arm it is in. If the result is not stored in a variable (`peek(c ? p : q)`), that pointer is not freed automatically.
  - `sizeof` is a compile-time `unsigned long` (`size_t`) constant; its operand is never evaluated. Arrays keep their full size (`sizeof(arr) / sizeof(arr[0])`), and `sizeof "abc"` is 4, as in gcc.
- **MIR CFG, Safety Checker & Drop Elaboration (`mir.c`):** Lowers functions into basic blocks (`BasicBlock`), turning `&&`/`||` into branches so they short-circuit (in `if`/`while`/`for` conditions, `&&`, `||` and `!` become control flow directly, so each operand gets its own branch), and runs forward dataflow analysis to catch:
  - Uninitialized variable reads. A variable counts as set once its address is taken, as in `scanf("%d", &x)`, unless the address becomes a `const T *`, which cannot set it. Limit: if whoever gets the address never sets the variable, for example because `scanf` failed and its result was not checked, that is not reported
  - Dangling stack pointers (`return &local`), including pointers into local arrays, however they were computed (`return buf + 1`), also by a function that returns one of its arguments: `return strcpy(buf, s)`, or a call to your own `char *skip(char *s)`. The checker looks into functions defined in the same file and knows the common libc ones; other functions are trusted
  - Global variables left with the address of a local: `current = &item;` is fine if the same function stores something else in `current` before `item` goes out of scope, on every path. Locals that live until the end of `main` are exempt, as the program ends with them
  - Memory that a parameter points to, left with the address of a local, the same way: Lua's `lj.previous = L->errorJmp; L->errorJmp = &lj; ... L->errorJmp = lj.previous;` is fine, as the function puts the old value back before `lj` is gone, on every path. If it does not, or the parameter itself is set to other memory in the function, it is an error (``cannot store address of stack variable `lj` into outliving pointer `L` ``). The same goes for a local pointer set once to memory from elsewhere, as in SQLite's `db = pVdbe->db; db->pnBytesFreed = &v; ...; db->pnBytesFreed = 0;`
  - The address of a local kept in owned heap memory or in a local array (`h->ip = &x`, `slots[0] = &x`), as Rust's `Box<Holder<'a>>` lives no longer than `'a`: reading a pointer back from there after `x` is gone, or returning `h`, is an error (``use of dangling pointer stored in `h`: `x` is no longer in scope``). A pointer read from there while `x` exists may be `&x`, so returning it is too
  - Use-after-free & double-free
  - Use-after-move (`note: value moved here`)
  - Passing a heap pointer to a function moves it only if the function may free or store it. The checker works that out for functions defined in the same file, also through the functions they call, and knows common libc ones, so after `strcpy(p, s)`, `fgets(p, n, f)` or your own `init(p)`, `p` is still yours. That includes those that return a handle, which does not point into the name they get (`opendir`, `popen`, `dlopen`), so a function that opens `path` does not keep it. Arguments passed through `...` (e.g. to `printf`) and to `const T *` parameters are borrowed too. Any other function that is only declared, or called through a pointer, is assumed to take the pointer. If the function may return its argument, `p` moves only when the result is stored or returned: after `return strcpy(p, s);` the caller owns it
  - Pointers computed from an owned one (`p + 1`, `char *end = strcpy(p, s)`) may not be used after it is freed or goes out of scope, and cannot be freed themselves
  - A parameter that the function may free, itself or through a function it calls, is owned by it as `malloc` memory is: storing it somewhere and then freeing it, freeing it twice, or using it after a call that frees it is an error. A local copy or cast of it (`state = (gz_statep)file`) is another name for it: freeing or moving either frees or moves both. Freeing memory loaded through a parameter (`free(state->msg)`) does not make the parameter owned
  - Storing such a pointer in a global, through a pointer, or by passing it to a function in this file that stores it (`g = p + 1`, `set_name(p)`) moves `p`, as storing `p` itself does, so its memory is not freed while it is still in use. This includes pointers in a struct that is stored or passed by value. The address of a moved pointer (`&p`) cannot be taken until it is set again, for example to `NULL`, nor that of a struct (`&s`) after one of its pointers was moved to a local variable. Memory that holds pointers into itself keeps its owner: `node->next = node`, or genann's `net->weight = (double *)((char *)net + sizeof(*net))`, since that memory cannot outlive itself. So does a parameter stored in new memory that only the parameter's own memory gets, as in zlib's `s = ZALLOC(strm, ...); s->strm = strm; strm->state = s;`: a function that does that does not keep `strm`, as long as `s` goes nowhere else (a global, the result, another parameter's memory, or a function that may keep it)
  - `q = realloc(p, n)` moves `p` to `q`, but where a test right after it finds `q` null, `p` still owns its memory, as when `realloc` fails: `if (!q) { free(p); return -1; }` and `return q ? q : p;` are fine
  - Limit: a function from another file that gets a pointer into the middle of owned memory (`write_all(buf + n, len)`), also inside a struct, is trusted not to keep it. If it does, that memory is still freed at the end of the owner's scope. Pass the owner itself (`buf`) to hand it over
  - Automatic `free()` insertion & conditional drop flags at scope exit
  - `goto` in any direction, including into a block. A jump ends the scope of the variables it leaves, so their memory is freed, and a variable whose initialization it skips counts as uninitialized
  - gcc's labels as values: `&&label` is a label's address (a `void *`), and `goto *p;` jumps to it, as in an interpreter's table of handlers, `static void *const ops[] = { &&op_add, ... }`. For the safety checks `goto *p` may go to any label whose address the function takes, and it ends the scope of the variables it leaves like any `goto`. It is one indirect `jmp`, after freeing what the jump leaves. Only when those labels are in different scopes, and memory has to be freed on the way to some of them, does it compare `p` with each label's address instead.
  - Loops with a constant condition: `do { ... } while (0)` runs once, and `while (1)` only ends at a `break`
  - Allocators: a function of the file that returns new memory, from `malloc`, `calloc` or another allocator, on every path that does not return null, and keeps no other pointer to it, is checked as `malloc` is. Its caller owns the result, which is freed automatically and checked for use after free and after a move: `xmalloc`, which stops the program when `malloc` fails, or a constructor that allocates a struct and fills it in. If it may return null, as a wrapper that does not check does, its callers must check; if it stops the program instead, they need not. The checks work on one file at a time, so an allocator in another file is an unknown function; one that is `static inline` in a header is seen in every file that includes it. A `realloc` wrapper is not one, since `realloc`'s result is not tracked either.
  - Per-field ownership: a heap pointer stored in a struct field (`s.buf`, or nested `o.in.buf`) is tracked like a local, so it is auto-freed when the struct goes out of scope, and use-after-free, double-free and use-after-move are caught on the field. Copying a struct (`b = a`), passing it by value, or returning it moves its owned fields; using the source afterwards is an error.
  - Shared & mutable borrows, checked like Rust's non-lexical lifetimes. A pointer to `const T` is a shared borrow; `&x` or `&*p` stored in a plain `T *` is a mutable borrow (a reborrow when taken from `p`); converting an owned `p` to `const T *` (`const int *r = p;`, or passing `p` to a `const int *` parameter) lends it instead of moving it. A borrow lasts until the last use of any pointer derived from it. While it is alive:
    - a shared borrow forbids assigning, mutably borrowing, moving or `free()`ing the borrowed memory, but allows reads and more shared borrows;
    - a mutable borrow forbids writing, moving, `free()`ing or borrowing the memory through anything else (``cannot assign to `x` because it is borrowed``). Reading it is allowed, since in C that can do no harm: the reader sees the value as it is then. So is lending it as `const` to a call that keeps nothing of it, such as liburing's `head = load_head(ring)` while `sq = &ring->sq` is in use. A `const` pointer that outlives the statement is still an error (``cannot borrow `x` as shared because it is also borrowed as mutable``). Memory that came from the caller may also be changed by a call that frees no memory: after `sq = &ring->sq`, liburing calls `_io_uring_get_sqe(ring)`, which changes `ring->sq`, and then reads `sq->sqe_tail`. `sq` still points there and sees the new value. A call that frees other memory is allowed too, as long as it neither frees nor keeps the pointer it is given: zlib takes `strm = &state->strm`, calls `gz_init(state)`, which may free buffers, and then uses `strm`. A pointer read out of that memory before such a call, as in `e = *d; clear(w); *e`, is still an error, since the call may have freed what it points to. A borrow is not in use after a call that never returns, such as mujs's `die(&g, "...")`, which always ends with `longjmp`; `longjmp` frees no memory. For a local, or memory this function allocated, that is still an error;
    - the owner must outlive it (`` `x` does not live long enough ``, or `` `*p` is freed when `p` goes out of scope, but it is still borrowed ``).
    Borrows are tracked per struct field, so disjoint fields can be borrowed independently, also through a pointer (`&p->a` and `p->b`). For a function in the same file, the compiler works out which arguments the result may come from. A function in another file is assumed to return a borrow from all its pointer arguments, like Rust's lifetime elision, except where the types rule it out: the result of `const char *name(int id, size_t *len)` does not point into `len`. The types also say whether the result may keep the address it got, as `parser = new_parser(&config)` may: a struct with no body, a `void *` result, or a member that may point to the argument's type count, also through members that point to other structs. A `void *` or `char *` member keeps only a `void *` or `char *` argument, so `v = get_value(doc, path, &err)` with an error struct `err` borrows nothing from `err`, while `opts = add_flag(opts, &flag)`, whose result has an `int *` member, keeps `flag` borrowed. A struct is taken to point into another only at its start, as `struct sockaddr` may into a `struct sockaddr_in`. An argument passed as another pointer type to a `void *` parameter is judged by its own type, so `list = prepend(list, &x)` with `int x` is not seen to keep `x`. After `int *e = at(&v, 0);`, `push(&v, 1)` is an error while `e` is still used, since it may move the elements. But if the types say that the result cannot be inside `v` itself, `v` can still be read, assigned to, and go out of scope. Whether a function in another file returns its argument is a guess, and so is whether it frees what it gets. So after `char *text = print(root);`, a call to `clear(root)` is an error only if this function owns `*root` (it called `malloc`), or if `text` surely points into it, like `const char *text = root;`. Otherwise both functions are trusted, as `root` itself is after the call. Converting `const T *` to `T *` is a type error, so a shared borrow cannot be upgraded. Setting a pointer that owns nothing ends no borrow: after `p = &curr->next; curr = *p;`, `p` can still be used. An argument that is evaluated before the call may still read what another one borrows (`f(&c, c.n)`). For functions in the same file, the compiler looks closer. One that only reads through a `T *` parameter borrows it as shared, so `sum(&x, &x)` is fine if `sum` writes to neither. After `Node *n = find(t, key);`, `n` can still be used after a call like `free_slot(t)` if that function cannot free any memory, also through what it calls. An address that is only compared (`if (p != &x)`) borrows nothing. Memory behind a member of the caller's struct is followed as well: after `int *p = v->data; clear(v);`, using `p` is an error if `clear` frees `v->data`, or may move it with `realloc()`, and so is using or freeing `v->data` again before it is set, here or in a function that always does so. This is only reported if the memory is gone on every path to the use. Array elements are not tracked (`a[i]` is pointer arithmetic), so `swap(&a[i], &a[j])` is allowed.
  - Freeing what was never allocated: `free` and `realloc` take only memory from `malloc`, `calloc` or `realloc`, so ``cannot free `p`: it points to a local variable, which was not allocated`` is an error, as is freeing a local array, a global, a function or a string literal, also through a cast, a member (`&s.f`) or pointer arithmetic. It is reported only when the pointer points there on every path that leads to the `free`; one that came from `malloc` on some path, from the caller, or from memory, is allowed. (gcc and clang warn about the plainest of these, as `-Wfree-nonheap-object`.)
  - Address escape: once `&x` is taken, code the checker cannot see may free the pointers in `x`, so they are no longer auto-freed (this prevents a double free with cleanup functions like `release(&s)`)
  - Null safety, like Rust's `Option<Box<T>>`: the result of `malloc`, `calloc` or `realloc`, or of an allocator of the file that may return null (see above), may be null, so dereferencing it (`*p`, `p[i]`, `p->f`, including through struct fields like `s.buf[0]`) before a null check is an error (``dereference of `p`, which may be null``). Calling a function pointer that may be null is an error in the same way. Checks are understood at branches: `if (p)`, `if (p != 0)`, `if (!p) return ...;`, `while (p && p[0])`, `if (!p || ...)`, and `if (p == 0) exit(1);` (`exit`, `abort` and `_Exit` never return, nor do functions declared `noreturn` and those in the same file that always end that way; a `noreturn` function that may return is an error). A pointer that was checked or dereferenced stays non-null until it is set, whatever later checks say (`if (!p) return 0; while (p && p->n) ...`). Two locals that are set together are followed as a pair, so in `if (!head) head = tail = n; else tail->next = n;`, `tail` needs no check. A pointer that is null only when a length is 0 is followed with that length: after `if (!p && len) return;`, `p` needs no check where the length must be above 0, as in `while (len > 0)`, `while (len--)`, `if (len >= 4)`, `for (i = 0; i < len; i++)` (with `i` only ever set to a constant that is not negative or counted up), or `switch (len & 3)` cases other than 0. For a signed length, being above 0 is what counts: after `if (!p && len > 0)`, `if (len)` is not enough. Unless it is exactly 0 where the pointer is null: after `if (!p) n = 0;`, `while (n--)` and `if (n)` are enough, as in SQLite's page cache. The link ends when the length is set to something new, except by masking or shifting it (`len &= 31`). The same holds for a count set together with the pointer, as in `n = list ? list->count : 0;` before `for (i = 0; i < n; i++) list->items[i]`, and for a flag that is only set when the pointer is, as in `ok = it && it->kind == 1;` before `if (ok) use(it->kind);`, also through copies and casts of either. An error code works the other way round: where a pointer is null only on paths that set `rc` to a constant other than 0, or to the result of a function that never returns 0 (`rc = SQLITE_CORRUPT_BKPT;`, or `report(11, line)` where `report` returns its first parameter), `if (rc == 0)`, `if (!rc)` and `if (rc) return ...;` leave it not null, as in SQLite's `if (!p) rc = SQLITE_NOMEM; else rc = fill(p); if (rc == SQLITE_OK) use(p);`. Either may have its address taken, as in `rc = get(&p); if (rc) return rc;`: what is known about `rc` then lasts until a call or a store that may change it. A branch whose test cannot hold on any path to it, like `if (n > 0)` right after `n = 0`, is never taken, so what holds at the test does not flow into it. A pointer assigned `0`, or on the null side of a test, is known to be null (``dereference of null pointer `p` ``), and one that is null on only some paths, like `p = 0; if (c) p = &x;`, may be null. A pointer read from a global variable may be null too, since globals start out zeroed and any call may change them: check it first, as in `if (log.lock) log.lock(1);`. The check lasts until something may set the pointer to null: a store to it; a store of a pointer or struct through another pointer, or a library call such as `memset`, if the global's address is passed on somewhere; a call to a function of the file that may set it to null itself or through what it calls; or a call to other code that may (a call through a pointer, or to a function in another file, which may call the functions whose address the file takes). `free`, `printf`, `memcpy` and other C library functions call no code of the program, unless they get a function pointer, as `qsort` does. A function that only this file can call starts with what holds at every call of it, and a call leaves set what the function always leaves set, so `if (!(buf = malloc(n))) return 1; parse();` in `main`, or an `init()` that allocates and checks, covers `parse()` and everything it calls. A file that defines `main` is taken to be the whole program: no other file calls its functions or sets its global variables, so this holds for its non-`static` functions and variables too. Functions that may run first (`main`, constructors, functions called by address or by nothing in the file) start with every global pointer unchecked. A test of `lp` in `if (!(lp = p = malloc(n)))` checks `p` too. To keep a checked pointer across other calls, copy it into a local (`struct Node *h = head; if (!h) return 0;`). Changes by other threads and signal handlers are not considered, and pointers in a global union always need a local copy. Each function reports an unchecked pointer once, by name (`E.row`). A `static` pointer that starts out set, like `static void *(*allocate)(size_t) = malloc;`, needs no check, unless the file takes its address or stores something in it that may be null. The same goes for the members of a `static` struct (`static struct Hooks hooks = { malloc, free };`), whose address may also be passed on as a pointer to `const`. A `const` global set by its initializer is trusted, so with `const struct Ops ops = {open_file};`, `ops.open()` needs no check. `static` locals follow the same rules. Storing an owned pointer in a global moves ownership there, as storing it through a pointer does. Pointers from parameters, other function calls and struct loads are trusted, as are pointers whose address was taken (`init(&p)` may set them) and pointers kept in arrays.
- **x86_64 Code Generator (`codegen.c`):** Emits System V AMD64 assembly (`.s`) and links native Linux binaries via `gcc`. A `switch` with more than four cases becomes jump tables where the values are close together, and a binary search where they are not. Uses constants directly in instructions, branches straight from comparisons, and keeps values that are set once and used soon after in registers. Other variables stay in memory, as do all named variables of a function that uses `volatile`. Keeps `%rsp` 16-byte aligned at every call, realigns the stack further for functions with over-aligned variables, passes the 7th and later arguments on the stack, and copies structs across their full size. `float`/`double` arithmetic uses SSE instructions, with NaN-correct comparisons and truncating conversions, and floating arguments and return values travel in `%xmm` registers per the ABI. Structs and unions follow the ABI's classification too: up to 16 bytes travel in general and `%xmm` registers according to their members, and larger ones, or ones with misaligned members, are passed on the stack and returned through a hidden pointer. Variadic functions save the argument registers to a register save area, and `va_list` uses the System V layout, so it can be passed straight to libc's `vprintf` family.

## Build & Usage

```bash
make

# Hello, world!
./cc_rust examples/hello.c -o hello
./hello

# Compile a C program to a native Linux binary
./cc_rust tests/features_test.c -o features_test
./features_test

# Inspect intermediate representations or assembly
./cc_rust tests/auto_drop_test.c --emit-ast
./cc_rust tests/auto_drop_test.c --emit-hir
./cc_rust tests/auto_drop_test.c --emit-mir
./cc_rust tests/auto_drop_test.c -S -o out.s

# Check and link a program of several files: each call to a function of another
# of them uses what that function does with its arguments
./cc_rust main.c list.c -o prog
./cc_rust src/*.c -Iinclude --check    # Only the checks: no output
```

### Command-line options

```
./cc_rust <input.c>... [options]
```

| Option | Effect |
|---|---|
| `-o <file>` | Write the binary (or the assembly, with `-S`) to `<file>`. Default: `a.out` |
| `-S` | Emit x86-64 assembly only; do not assemble or link. With several input files, each goes to its name with `.s` for `.c`, in the current directory, and `-o` is an error |
| `--check` | Run the checks only, and write nothing |
| `-E` | Preprocess only: print the expanded tokens to stdout |
| `-I <dir>` | Search `<dir>` for `#include` files, before the system directories |
| `-D <name>[=value]` | Define a macro (the value defaults to `1`) |
| `-U <name>` | Undefine a macro |
| `--emit-ast` | Print the parsed AST and exit |
| `--emit-hir` | Print the type-checked HIR and exit |
| `--emit-mir` | Print the MIR control-flow graph, after drop elaboration, and exit |
| `--no-safety` | Compile as plain C: skip the safety and borrow checker, and insert no `free()` (which is only right in code that passed the checks) |
| `--no-color` | Print diagnostics without ANSI colors |
| `-h`, `--help` | Show the usage message |

Several input files are checked together and linked into one program: what a function does with the pointers it gets is worked out across all of them, and a call to a function of another file uses that, as a call within one file does. A `static` function belongs to its own file only. Each file is preprocessed and compiled on its own, as with gcc. Linking uses `gcc`, so programs can call libc, and libm without `-lm`, and `#include <stdio.h>` reads the system's own C library headers (see the preprocessor above for what is supported). `va_list`, `va_start` and the rest of `<stdarg.h>` are built in, so including it is optional.

### Make targets

| Target | What it does |
|---|---|
| `make` | Build `cc_rust` (with AddressSanitizer and UBSan enabled) |
| `make test` | The full suite: runtime tests, gcc ABI interop, reject/accept safety tests, `self-check`, then `difftest` |
| `make difftest` | Compare `tests/diff/*.c`, `float_test.c` and `variadic_test.c` against gcc, plus 40 random programs (seeds 1–40) and 20 random struct-passing tests |
| `make fuzz` | Compare `N` random programs, and run `N` ownership and `N` struct-passing tests (default 200) starting at seed `SEED` (default: the current time) |
| `make self` | Build cc_rust with cc_rust (stage 2), and again with that (stage 3), in `build/self/`, with the safety checks; the two must give the same assembly |
| `make self-test` | `make self`, then the full suite of `make test` with the stage 2 compiler |
| `make self-check` | Check cc_rust's own source with cc_rust, its files together: it must pass every check |
| `make run` | Print `cc_rust --help` |
| `make clean` | Remove `build/` and the binary |

The comparison scripts also take arguments and environment variables:

| Script | Arguments and variables |
|---|---|
| `tests/difftest.sh [-k] FILE.c...` | `-k` keeps going after a mismatch. `CC_RUST` (default `./cc_rust`), `GCC` (default `gcc`), `WORK` (default `build/difftest`), `TIMEOUT` seconds per run (default 10) |
| `tests/fuzz/fuzz.sh FIRST_SEED COUNT` | `GCC` (default `gcc`), `WORK` (default `build/fuzz`) |
| `tests/fuzz/own.sh FIRST_SEED COUNT` | `WORK` (default `build/fuzz_own`) |
| `tests/fuzz/abi.sh FIRST_SEED COUNT` | `CC_RUST` (default `./cc_rust`), `GCC` (default `gcc`), `WORK` (default `build/abi`) |

## Testing

```bash
make test
```

Compiles and runs the programs in `tests/`, checking their output. It also links against `gcc`-built harnesses to check that call sites are 16-byte aligned and that `float`/`double` arguments and returns interoperate with `gcc` code in both directions, and that unsafe or ill-typed programs, such as a use-after-move or bitwise operators on `double`, are rejected at compile time. CI runs the same suite on every push.

Safety checker tests are data-driven:

- `tests/reject/*.c`: each program must fail to compile with exactly the diagnostics listed in its `// expect-error:` (and `// expect-note:`) header lines, and no others.
- A test in either directory is compiled together with the files its `// also-compile:` lines name, relative to it (in `parts/`), to test checks across files.
- `tests/accept/*.c`: each program must compile cleanly and exit with the status in its `// expect-exit:` header, guarding against false positives. CI also runs these under Valgrind to verify that automatic drop insertion neither leaks nor double-frees.

To add a case, drop a new file into either directory.

`tests/limits.py` generates programs far larger than any fixed-size table the compiler once had: 600-statement blocks, 400 functions, 150-field structs, 60 parameters, 200 `case` labels, 300 heap locals in one scope, 100 nested loops, 300 typedefs, macros with 50 parameters or arguments of 1,200 tokens, and 150 nested `#ifndef`s. Each must exit with the same status as its gcc build. The two depth limits that remain, 200 nested `#include`s and 256 nested macro expansions, must be reported as errors.

Nesting is limited to 10,000 levels: parentheses, nested statements, the height of an expression (a chain like `1 + 1 + ... + 1` is as tall as it is long), and pointer levels in one type. Every pass recurses once per level, so the compiler runs on a thread with a 512 MB stack, which is reserved but only touched as deep code needs it. Deeper input is reported as ``code is nested too deeply`` instead of crashing the compiler. `tests/limits.py` compiles code nested 9,900 levels deep in each of these ways, matching gcc, and checks that 10,100 levels and 200,000 parentheses are rejected with that single error.

### Differential testing against gcc

`make test` also compiles every program in `tests/diff/` (plus `float_test.c` and `variadic_test.c`) with both cc_rust and gcc, and requires identical output and exit status. It then does the same for 40 randomly generated programs (`tests/fuzz/gen.py`, seeds 1–40). Random programs are first run under gcc's UndefinedBehaviorSanitizer and skipped if they hit undefined behavior, so only well-defined programs are compared.

```bash
tests/difftest.sh path/to/program.c   # compare one program against gcc
make fuzz                             # 200 programs from a fresh random seed
make fuzz SEED=1000 N=500             # a specific, reproducible range
python3 tests/fuzz/gen.py 1234        # print the program for a failing seed
```

Failing fuzz programs are kept in `build/fuzz/fail_SEED.c`.

`tests/fuzz/own.sh` checks the `free()` calls that the compiler inserts. `tests/fuzz/own_gen.py` writes random programs that pass heap pointers through functions, structs and globals. The compiler may reject them, but a program that it accepts, and that runs cleanly under AddressSanitizer when built with gcc, must not free anything twice or use freed memory when built with cc_rust.

`tests/fuzz/abi.sh` checks the calling convention for structs. For each seed, `tests/fuzz/abi_gen.py` writes random struct and union types and functions that take and return them by value, with `long double` and other scalars among them and in `...`, with callers and callees in separate files. Every pairing of cc_rust and gcc must then print the same as gcc alone. A failing seed's files are kept in `build/abi/SEED/`.

`tests/headers/*.c` include the system's own headers (`<stdio.h>`, `<stdlib.h>`, `<inttypes.h>`, ...) and are compared against gcc the same way. `tests/headers.sh` also compiles `hello.c` after `gcc -E -P`, which takes the headers' GCC-only paths (`__attribute__`, `__asm__` labels), to keep the parser able to read them. `tests/pp.sh` compares `cc_rust -E` with `gcc -E` token for token on `tests/pp/*.c`, and `tests/diff/preprocessor.c` checks macro results, `#if` arithmetic and the predefined macros at run time.

## Examples

Every diagnostic below is real compiler output (`--no-color`).

### Hello, world!

[`examples/hello.c`](examples/hello.c), with the system's `<stdio.h>`:

```c
#include <stdio.h>

int main() {
    printf("Hello, world!\n");
    return 0;
}
```

```console
$ ./cc_rust examples/hello.c -o hello
$ ./hello
Hello, world!
```

### Automatic `free()`

Heap pointers are freed when their owner goes out of scope, including pointers stored in struct fields. This program prints `3` and runs clean under Valgrind; built with gcc, the same source leaks both allocations.

```c
int printf(const char *fmt, ...);
void *malloc(int size);

struct Buffer {
    int *data;
    int len;
};

int main() {
    int *scratch = malloc(16);
    if (!scratch) return 1;
    struct Buffer b;
    b.data = malloc(64);
    if (!b.data) return 1;
    b.len = 16;
    scratch[0] = 1;
    b.data[0] = 2;
    printf("%d\n", scratch[0] + b.data[0]);
    return 0;   // no free() needed: both allocations are freed here
}
```

`--emit-mir` shows the inserted drops at the end of `main` (each early `return 1;` frees whatever was allocated before it, too):

```
    _14(_t14) = free(_1(b).data);
    StorageDead(_1);
    _15(_t15) = free(_0(scratch));
    StorageDead(_0);
    return 0;
```

### Use-after-free

```c
void *malloc(int size);
void free(void *p);

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 42;
    free(p);
    return *p;
}
```

```
error: use of freed pointer `p` (use-after-free)
  --> uaf.c:9:5
   |
 9 |     return *p;
   |     ^^^^^^ dereferenced after `free()`

error: aborting due to 1 previous error(s)
```

### Double free

```c
void *malloc(int size);
void free(void *p);

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    free(p);
    free(p);
    return 0;
}
```

```
error: double free of pointer `p` (value already freed)
  --> dfree.c:8:9
   |
 8 |     free(p);
   |         ^ freed a second time here

error: aborting due to 1 previous error(s)
```

### Use after move

Passing an owned pointer to a function moves it, unless the checker can see that the function only uses it. It cannot look into `consume`, which is only declared here.

```c
void *malloc(int size);
void consume(int *p);

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    consume(p);
    *p = 1;
    return 0;
}
```

```
error: use of moved pointer `p`
  --> move.c:8:8
   |
 8 |     *p = 1;
   |        ^ dereferenced after move

note: value moved here
  --> move.c:7:12
   |
 7 |     consume(p);
   |            ^ ownership transferred here

error: aborting due to 1 previous error(s)
```

### Dereferencing a pointer that may be null

`malloc()` returns null when it fails, so its result must be checked before it is used, like Rust's `Option<Box<T>>`. `if (p)`, `if (p != 0)`, `if (!p) return ...;`, `if (p == 0) exit(1);` and `p && p->x` all count as checks.

```c
void *malloc(int size);

int main() {
    int *counts = malloc(40);
    for (int i = 0; i < 10; i++) {
        counts[i] = 0;
    }
    return 0;
}
```

```
error: dereference of `counts`, which may be null
  --> null_bad.c:6:19
   |
 6 |         counts[i] = 0;
   |                   ^ `counts` is not checked for null before this use

note: `malloc()` returns null when the allocation fails
  --> null_bad.c:4:25
   |
 4 |     int *counts = malloc(40);
   |                         ^ `counts` may be null from here: check it with `if (counts)` or `if (!counts) return ...;`

error: aborting due to 1 previous error(s)
```

A pointer set to `0`, or on the null side of a test, is known to be null:

```c
struct Node { int value; struct Node *next; };

int last_value(struct Node *head) {
    struct Node *cur = head;
    while (cur != 0) {
        cur = cur->next;
    }
    return cur->value;
}
```

```
error: dereference of null pointer `cur`
  --> list_bad.c:8:5
   |
 8 |     return cur->value;
   |     ^^^^^^ `cur` is null here

note: `cur` is null because of this
  --> list_bad.c:5:5
   |
 5 |     while (cur != 0) {
   |     ^^^^^ set to null or tested as null here

error: aborting due to 1 previous error(s)
```

### Dangling pointer to a local

```c
int *make_counter() {
    int count = 0;
    return &count;
}
```

```
error: cannot return reference to local variable `count` (dangling stack pointer)
  --> dangle.c:3:5
   |
 3 |     return &count;
   |     ^^^^^^ returns a pointer to data owned by the current function

error: aborting due to 1 previous error(s)
```

### Writing to a mutably borrowed variable

A plain `T *` taken with `&x` is a mutable borrow: until its last use, `x` itself cannot be written, moved or borrowed again. Reading `x` is allowed, as in C: the reader sees what `*m` last stored.

```c
int main() {
    int x = 1;
    int *m = &x;      // mutable borrow
    x = 5;            // write while m is still in use
    *m = 2;
    return x;
}
```

```
error: cannot assign to `x` because it is borrowed
  --> mut_bad.c:4:7
   |
 4 |     x = 5;            // write while m is still in use
   |       ^ `x` is assigned to here but it was already borrowed

note: `x` is borrowed here
  --> mut_bad.c:3:14
   |
 3 |     int *m = &x;      // mutable borrow
   |              ^ mutable borrow occurs here

note: borrow later used here
  --> mut_bad.c:5:8
   |
 5 |     *m = 2;
   |        ^ borrow later used here

error: aborting due to 1 previous error(s)
```

### Freeing memory that is still borrowed

A `const T *` is a shared borrow. The allocation cannot be freed, moved or written while the borrow is still used.

```c
void *malloc(int size);
void free(void *p);

int main() {
    int *items = malloc(8);
    if (!items) return 1;
    items[0] = 7;
    const int *first = items;   // shared borrow of *items
    free(items);
    return *first;
}
```

```
error: cannot free `items` because `*items` is borrowed
  --> borrow_bad.c:9:9
   |
 9 |     free(items);
   |         ^ `*items` is freed here while still borrowed

note: `*items` is borrowed here
  --> borrow_bad.c:8:24
   |
 8 |     const int *first = items;   // shared borrow of *items
   |                        ^^^^^ shared borrow occurs here

note: borrow later used here
  --> borrow_bad.c:10:5
   |
10 |     return *first;
   |     ^^^^^^ borrow later used here

error: aborting due to 1 previous error(s)
```

The fix is to finish with the borrow first. Parameters declared `const T *` borrow rather than take ownership, so the same pointer can be lent any number of times:

```c
void *malloc(int size);
void free(void *p);

int sum(const int *xs, int n) {     // borrows, does not take ownership
    int total = 0;
    for (int i = 0; i < n; i++) {
        total += xs[i];
    }
    return total;
}

int main() {
    int *items = malloc(8);
    if (!items) return 1;
    items[0] = 7;
    items[1] = 8;
    int a = sum(items, 2);   // lends items...
    int b = sum(items, 2);   // ...so it can be lent again
    free(items);
    return a + b;
}
```

### Variadic functions and floating point

`va_list` uses the System V layout, and `double` values travel in SSE registers. The output matches gcc's: `2.67`.

```c
#include <stdarg.h>
int printf(const char *fmt, ...);

double average(int count, ...) {
    va_list ap;
    va_start(ap, count);
    double total = 0.0;
    for (int i = 0; i < count; i++) {
        total += va_arg(ap, double);
    }
    va_end(ap);
    return total / count;
}

int main() {
    printf("%.2f\n", average(3, 1.5, 2.5, 4.0));
    return 0;
}
```
