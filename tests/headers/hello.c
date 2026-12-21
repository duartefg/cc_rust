// The usual hello world, with the system's own headers. Until the preprocessor can
// read them, tests/headers.sh runs gcc's preprocessor first: this checks that the
// parser and type checker accept everything those headers declare.
#include <stdio.h>
#include <string.h>

int main(void) {
    char buf[64];
    printf("Hello, World!\n");
    snprintf(buf, sizeof(buf), "%s-%d", "cc_rust", 42);
    puts(buf);
    printf("strlen %lu, strcmp %d\n", strlen(buf), strcmp(buf, "cc_rust-42"));
    fprintf(stdout, "fprintf to stdout\n");
    fputs("fputs to stdout\n", stdout);

    int n = 0;
    sscanf("17 apples", "%d", &n);   // Declared with an `__asm__` label in glibc
    printf("sscanf read %d\n", n);

    char copy[16];
    strcpy(copy, "copied");
    printf("%s, EOF is %d\n", copy, EOF);
    return 0;
}
