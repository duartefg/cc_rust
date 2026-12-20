#ifndef COMPILER_CODEGEN_H
#define COMPILER_CODEGEN_H

#include "mir.h"
#include <stdbool.h>

// Emits System V AMD64 x86_64 assembly for all defined functions in `mir` to `out_asm_path`
bool codegen_emit_x86_64(const MirModule *mir, const char *out_asm_path);

#endif // COMPILER_CODEGEN_H
