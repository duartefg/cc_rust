// Built with `--no-safety`, and rejected without it: `make_text` returns a pointer into a
// block it allocated, as the `sds` library does. No `free()` may be inserted.
#include <stdlib.h>
#include <string.h>

static char *make_text(const char *from) {
    char *block = malloc(strlen(from) + 5);
    if (!block) return NULL;
    char *text = block + 4;
    strcpy(text, from);
    return text;
}

int main(void) {
    char *a = make_text("first"), *b = make_text("other");
    int ok = a && b && strcmp(a, "first") == 0 && strcmp(b, "other") == 0;
    if (a) free(a - 4);
    if (b) free(b - 4);
    return ok ? 0 : 1;
}
