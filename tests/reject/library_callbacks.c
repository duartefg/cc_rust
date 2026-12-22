// expect-error: dereference of `by_signal`, which may be null
// expect-error: dereference of `by_fork`, which may be null
// expect-error: dereference of `by_flush`, which may be null
// expect-error: dereference of `by_close`, which may be null
// Some library calls run functions of the program that they are not given: `raise` runs a
// signal handler, `fork` the handlers of `pthread_atfork`, and once the program has a stream
// of its own (`fopencookie`), any stdio call may run its functions. Such a call may change any
// global pointer that those functions may, as an unknown call does.
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int x = 1;
static int *by_signal, *by_fork, *by_flush, *by_close;

static void on_signal(int sig) { (void)sig; by_signal = NULL; }
static void before_fork(void) { by_fork = NULL; }
static ssize_t on_write(void *cookie, const char *buf, size_t n) {
    (void)cookie;
    (void)buf;
    by_flush = by_close = NULL;
    return (ssize_t)n;
}

int main(void) {
    int r = 0;
    signal(SIGUSR1, on_signal);
    by_signal = &x;
    raise(SIGUSR1);
    r += *by_signal;

    pthread_atfork(before_fork, NULL, NULL);
    by_fork = &x;
    pid_t p = fork();
    if (p == 0) _exit(0);
    waitpid(p, NULL, 0);
    r += *by_fork;

    cookie_io_functions_t io = { NULL, on_write, NULL, NULL };
    FILE *f = fopencookie(NULL, "w", io);
    if (!f) return 1;
    by_flush = by_close = &x;
    fputs("hi", f);
    fflush(f);
    r += *by_flush;
    fclose(f);
    r += *by_close;
    return r;
}
