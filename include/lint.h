#ifndef COMPILER_LINT_H
#define COMPILER_LINT_H

#include "hir.h"
#include "diag.h"

// rustc-style lints and checks over the type-checked HIR:
//   - E0308 non-`void` function that can reach its end without `return`
//   - unused_variables, unreachable_code, dead_code (warn by default)
//   - overflowing_literals, arithmetic_overflow, unconditional_panic (deny by default)
void lint_check_module(const HirModule *mod, DiagEngine *diag);

#endif // COMPILER_LINT_H
