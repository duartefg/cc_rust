// expect-exit: 42
// `goto` out of scopes frees what it leaves, and a cleanup label works as usual.
#include <stdlib.h>
#include <string.h>

static int length(const char *name, size_t *len);
static int read_all(int fail) {
    int result = -1;
    char *a = NULL, *b = NULL;
    a = malloc(8);
    if (!a) goto out;
    if (fail == 1) goto out;
    b = malloc(8);
    if (!b || fail == 2) goto out;
    strcpy(b, "ok");
    result = (int)strlen(b);
out:
    free(b);
    free(a);
    return result;
}

static int automatic(int n) {
    int t = 0;
retry:;
    char *p = malloc(4);
    if (!p) return -1;
    p[0] = (char)n;
    for (int i = 0; i < 3; i++) {
        char *q = malloc(4);
        if (!q) goto done;
        q[0] = 2;
        t += q[0];
        if (i == 1) goto done;
    }
done:
    t += p[0];
    if (n-- > 0) goto retry;
    return t;
}

struct Buf { char data[8]; int used; };
#define PUT(b, c) ((void)((b)->used < 8 || grow((b))), ((b)->data[(b)->used++] = (c)))
static int grow(struct Buf *b) { b->used = 0; return 1; }
static int length(const char *name, size_t *len) { *len = strlen(name); return 1; }
const char *find_name(int id, size_t *len);
const char *find_name(int id, size_t *len) { *len = id ? 3 : 1; return id ? "abc" : "z"; }

int main(void) {
    int t = read_all(0) + read_all(1) + read_all(2);     // 2 - 1 - 1
    t += automatic(3);                                   // 4 * 4 + 6
    struct Buf b = { "", 0 };
    PUT(&b, 'x');
    PUT(&b, 'y');
    t += b.used;                                         // 2
    size_t len;
    const char *name = find_name(1, &len);
    len += 2;                                            // `name` cannot point into it
    t += (int)len + (name[0] == 'a');                    // 6
    t += length(name, &len) ? (int)len : 0;              // 3
    return t + 9;
}
