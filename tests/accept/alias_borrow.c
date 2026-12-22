// expect-exit: 42
// A call of an alias is one of its target to the safety checks: `measure` only reads its
// `char *` argument, so `text` is still the caller's after `length(text)`, and is freed at the end
#include <stdlib.h>
#include <string.h>

static size_t measure(char *s) {
    return strlen(s);
}
static size_t length(char *s) __attribute__((alias("measure")));

int main(void) {
    char *text = malloc(16);
    if (!text) return 1;
    strcpy(text, "forty-one");
    size_t n = length(text);
    text[0] = 'F';
    return (int)n + (text[0] == 'F') * 33;
}
