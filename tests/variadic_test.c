// Variadic functions: calling libc's printf/vprintf and defining functions with `...`.
// Also compiles with gcc, whose output this test's expected output was checked against.
#include <stdarg.h>

int printf(const char *fmt, ...);
int vprintf(const char *fmt, va_list ap);
int snprintf(char *buf, int size, const char *fmt, ...);
void *malloc(int size);
void free(void *p);

// Unnamed ints: the first 5 arrive in registers, the rest on the stack
int sum_ints(int n, ...) {
    va_list ap;
    va_start(ap, n);
    int total = 0;
    for (int i = 0; i < n; i++) {
        total += va_arg(ap, int);
    }
    va_end(ap);
    return total;
}

// A named double shifts where unnamed doubles start in the SSE save area
double avg(double scale, int n, ...) {
    va_list ap;
    va_start(ap, n);
    double total = 0;
    for (int i = 0; i < n; i++) {
        total += va_arg(ap, double);
    }
    va_end(ap);
    return total / n * scale;
}

// Mixed kinds driven by a spec string: i = int, d = double, s = string
void show(const char *spec, ...) {
    va_list ap;
    va_start(ap, spec);
    for (int i = 0; spec[i] != 0; i++) {
        if (spec[i] == 'i') {
            printf("[i %d]", va_arg(ap, int));
        } else if (spec[i] == 'd') {
            printf("[d %.2f]", va_arg(ap, double));
        } else if (spec[i] == 's') {
            printf("[s %s]", va_arg(ap, char *));
        }
    }
    va_end(ap);
    printf("\n");
}

// Forward a va_list to libc
void log_line(const char *prefix, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("%s: ", prefix);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

// va_copy lets the arguments be walked twice
int max_minus_min(int n, ...) {
    va_list ap;
    va_list again;
    va_start(ap, n);
    va_copy(again, ap);
    int hi = va_arg(ap, int);
    for (int i = 1; i < n; i++) {
        int v = va_arg(ap, int);
        if (v > hi) hi = v;
    }
    int lo = va_arg(again, int);
    for (int i = 1; i < n; i++) {
        int v = va_arg(again, int);
        if (v < lo) lo = v;
    }
    va_end(again);
    va_end(ap);
    return hi - lo;
}

int main() {
    char c = 'A';
    float f = 1.5f;
    printf("printf: %d %c %.1f %s %x\n", 42, c, f, "str", 255);
    printf("many: %d %d %d %d %d %d %d %d\n", 1, 2, 3, 4, 5, 6, 7, 8);
    printf("doubles: %g %g %g %g %g %g %g %g %g %g\n",
           0.5, 1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5, 9.5);

    printf("sum_ints: %d %d %d\n", sum_ints(0), sum_ints(3, 1, 2, 3),
           sum_ints(10, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10));
    printf("avg: %g %g\n", avg(1, 2, 1.0, 2.0),
           avg(2, 10, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0));
    show("isdi", 7, "seven", 7.25, -3);
    show("ddddddddds", 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, "after the save area");
    log_line("log", "%d + %d = %d (%s)", 2, 3, 5, "ok");
    printf("max_minus_min: %d\n", max_minus_min(5, 4, -2, 9, 0, 3));

    char buf[32];
    snprintf(buf, 32, "%05d|%.3f", 42, 3.14159);
    printf("snprintf: %s\n", buf);

    // Passing a heap pointer through `...` borrows it, so freeing it afterwards is fine
    int *p = malloc(4);
    if (!p) return 1;
    *p = 9;
    printf("heap: %d %d\n", *p, p != 0);
    free(p);
    return 0;
}
