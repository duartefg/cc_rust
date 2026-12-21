// Headers that declare enums, and calls into the libraries behind them
#define _DEFAULT_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/time.h>
#include <unistd.h>
#include <wctype.h>

int main(void) {
    int letters = 0, digits = 0, punct = 0;
    for (int c = 0; c < 128; c += 1) {
        letters += isalpha(c) ? 1 : 0;
        digits += isdigit(c) ? 1 : 0;
        punct += ispunct(c) ? 1 : 0;
    }
    printf("%d %d %d %c%c\n", letters, digits, punct, toupper('q'), tolower('Q'));
    printf("%d %d %d\n", _ISupper, _ISalnum, iswalpha('x') != 0);

    double x = 2.0;
    printf("%.6f %.6f %.6f %.2f\n", sqrt(x), pow(x, 0.5), sin(x), M_PI);
    printf("%d %d\n", FP_NAN, FP_NORMAL);
    printf("%d %d\n", DT_DIR, DT_REG);
    printf("%d %d\n", PTHREAD_MUTEX_RECURSIVE, PTHREAD_CREATE_DETACHED);
    printf("%d %d\n", ITIMER_REAL, ITIMER_PROF);
    printf("%d %d %d\n", _SC_PAGESIZE, _PC_PATH_MAX, sysconf(_SC_PAGESIZE) > 0);
    return 0;
}
