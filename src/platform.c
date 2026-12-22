// The POSIX versions of the functions in platform.h: see there. This file is the only one
// that is not plain C11, and the only one that asks for POSIX's declarations.
#define _POSIX_C_SOURCE 200809L
#include "platform.h"
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

bool platform_stderr_is_terminal(void) {
    return isatty(STDERR_FILENO);
}

unsigned long platform_process_id(void) {
    return (unsigned long)getpid();
}

bool platform_is_file(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

bool platform_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

typedef struct {
    void (*fn)(void *);
    void *arg;
} ThreadStart;

static void *run_thread(void *p) {
    ThreadStart *start = p;
    start->fn(start->arg);
    return NULL;
}

bool platform_run_with_stack(void (*fn)(void *), void *arg, size_t stack_size) {
    ThreadStart start = { fn, arg };
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) return false;
    pthread_t thread;
    if (pthread_attr_setstacksize(&attr, stack_size) != 0 ||
        pthread_create(&thread, &attr, run_thread, &start) != 0) {
        pthread_attr_destroy(&attr);
        return false;
    }
    pthread_attr_destroy(&attr);
    pthread_join(thread, NULL);
    return true;
}
