// expect-exit: 42
// When `realloc` fails, the block it was given is still there, and still its owner's: the
// failure path can use it, free it, or return it, as sds and zlib's tests do.
#include <stdlib.h>
#include <string.h>

static int use_old(size_t size) {
    char *p = malloc(4);
    if (!p) return 0;
    strcpy(p, "abc");
    char *q = realloc(p, size);
    if (!q) {
        int r = p[1];   // 'b'
        free(p);
        return r;
    }
    free(q);
    return 0;
}

static char *old_or_new(size_t size) {
    char *in = malloc(8);
    if (!in) exit(1);
    strcpy(in, "kept");
    char *re = realloc(in, size);
    return re == NULL ? in : re;
}

static int grow_list(int n, int fail) {
    int slots = 2, count = 0;
    char **tokens = malloc(sizeof(char *) * 2);
    if (!tokens) return -1;
    for (int i = 0; i < n; i++) {
        if (i >= slots) {
            slots *= 2;
            char **more = realloc(tokens, fail ? (size_t)-1 / 2 : (size_t)slots * sizeof(char *));
            if (more == NULL) goto cleanup;
            tokens = more;
        }
        tokens[i] = NULL;
        count++;
    }
    free(tokens);
    return count;
cleanup:
    free(tokens);
    return -count;
}

int main(void) {
    size_t huge = (size_t)-1 / 2;
    char *a = old_or_new(huge), *b = old_or_new(64);
    int r = use_old(huge) - 'b' + use_old(8) + (int)strlen(a) + (int)strlen(b);   // 0 + 0 + 4 + 4
    free(a);
    free(b);
    return r + grow_list(10, 0) + grow_list(10, 1) + 26;   // 8 + 10 - 2 + 26
}
