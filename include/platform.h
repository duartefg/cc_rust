#ifndef PLATFORM_H
#define PLATFORM_H

// What the compiler needs from the system beyond the C11 library. The compiler is C11
// throughout; these functions are POSIX, and src/platform.c is the only file that includes
// a POSIX header. To build on another system, give src/platform.c its own versions.
#include <stdbool.h>
#include <stddef.h>

// Has gcc and clang check the calls of a printf-like function, whose format is parameter
// `fmt`, never null, and whose values start at parameter `first`; other compilers skip the check
#if defined(__GNUC__)
#define PRINTF_LIKE(fmt, first) __attribute__((format(printf, fmt, first), nonnull(fmt)))
#else
#define PRINTF_LIKE(fmt, first)
#endif

// Whether standard error is a terminal, so that diagnostics may be colored
bool platform_stderr_is_terminal(void);

// A number unique to this process among those running, for names of temporary files
unsigned long platform_process_id(void);

// Whether `path` names a regular file, or a directory
bool platform_is_file(const char *path);
bool platform_is_dir(const char *path);

// Runs `fn(arg)` on a new thread with a stack of `stack_size` bytes, and waits for it to end.
// Returns false, without running `fn`, if no such thread could be made.
bool platform_run_with_stack(void (*fn)(void *), void *arg, size_t stack_size);

#endif
