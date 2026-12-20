#ifndef COMPILER_CODEGEN_H
#define COMPILER_CODEGEN_H

#include "mir.h"
#include "diag.h"
#include <stdbool.h>

typedef struct {
    // Emit rustc-debug-style runtime checks: `+ - *` and negation overflow on `int`,
    // `/` and `%` overflow, and out-of-range shift amounts. Division by zero and
    // array bounds checks are always emitted, as in Rust.
    bool overflow_checks;
    const DiagEngine *diag; // Source lookup for panic locations (`file:line:col`)
} CodegenOptions;

// Emits System V AMD64 x86_64 assembly for all defined functions in `mir` to `out_asm_path`
bool codegen_emit_x86_64(const MirModule *mir, const char *out_asm_path,
                         const CodegenOptions *opts);

#endif // COMPILER_CODEGEN_H
