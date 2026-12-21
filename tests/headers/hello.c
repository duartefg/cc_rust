// The usual hello world, with the system's own headers: compiled as it is (our
// preprocessor reads glibc's headers) and, by tests/headers.sh, after gcc's
// preprocessor, which takes the headers' GCC-only paths.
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
