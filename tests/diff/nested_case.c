// `case` and `default` labels inside statements of a `switch`: Duff's device, a decoder
// that resumes where it stopped as bzip2's does, and an arm that runs into a `case` inside
// the block of the arm before it, as SQLite's interpreter has
#include <stdio.h>
#include <string.h>

static void copy(char *to, const char *from, int count) {
    int n = (count + 7) / 8;
    if (count == 0) return;
    switch (count % 8) {
    case 0: do { *to++ = *from++;
    case 7:      *to++ = *from++;
    case 6:      *to++ = *from++;
    case 5:      *to++ = *from++;
    case 4:      *to++ = *from++;
    case 3:      *to++ = *from++;
    case 2:      *to++ = *from++;
    case 1:      *to++ = *from++;
            } while (--n > 0);
    }
}

// Reads digits a few at a time; `state` says where to go on in the next call
struct decoder { int state, i, sum; };

#define NEED(st) case st: d->state = st; if (*pos >= len) return 0;

static int feed(struct decoder *d, const char *text, int len, int *pos) {
    switch (d->state) {
    case 0:
        d->sum = 0;
        for (d->i = 0; d->i < 3; d->i++) {
            NEED(1)
            d->sum = d->sum * 10 + (text[(*pos)++] - '0');
        }
        NEED(2)
        if (text[(*pos)++] != ';') return -1;
        d->state = 0;
        return 1;
    default:
        return -1;
    }
}

static const char *kind(int op) {
    const char *name = "none";
    switch (op) {
    case 1: {
        name = "reopen";
        if (op > 5) break;
    case 2:
        name = op == 2 ? "open" : "reopen, then open";
        break;
    }
    case 3:
        if (op == 3) {
            name = "close";
    default:
            if (op != 3) name = "other";
        }
    }
    return name;
}

int main(void) {
    char out[32] = "";
    for (int count = 0; count <= 19; count += 3) {
        memset(out, '.', sizeof out - 1);
        copy(out, "abcdefghijklmnopqrstuvwxyz", count);
        printf("%2d %s\n", count, out);
    }
    struct decoder d = { 0, 0, 0 };
    const char *parts[] = { "1", "23;", "45", "6", ";", "78" };
    for (int k = 0; k < 6; k++) {
        int pos = 0;
        int r = feed(&d, parts[k], (int)strlen(parts[k]), &pos);
        printf("%s -> %d, state %d, sum %d\n", parts[k], r, d.state, d.sum);
    }
    for (int op = 0; op <= 4; op++) printf("%d %s\n", op, kind(op));
    return 0;
}
