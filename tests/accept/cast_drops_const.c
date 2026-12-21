// expect-exit: 42
// Casts that drop `const`, `->` on an array, and `static` pointers that are never null.
#include <stdlib.h>
#include <string.h>

struct Item { const char *name; int size; };
static char *skip(const char *s) { while (*s == ' ') s++; return (char *)s; }
static int by_size(const void *a, const void *b) {
    return (*(struct Item **)a)->size - (*(struct Item **)b)->size;
}

static void *(*allocate)(size_t) = malloc;
static void (*release)(void *) = free;
static const char *label = "start";
static int counter = 5;
static int *count = &counter;
void set_functions(void *(*a)(size_t), void (*r)(void *)) { allocate = a; release = r; }
static void relabel(int c) { label = c ? "yes" : "no"; }

int main(void) {
    struct Item item = { NULL, 1 };
    item.name = strdup("abc");
    free((void *)item.name);

    const char *kept = malloc(8);                // Only this pointer has it
    if (!kept) return 1;
    strcpy((char *)kept, "  xyz");
    char *end = skip(kept);
    end[0] = 'X';
    int t = kept[2] == 'X' ? 10 : 0;             // 10
    free((char *)kept);

    struct Item one[1], a = { "a", 3 }, b = { "b", 2 };
    one->size = 20;                              // `->` on an array
    one->name = "n";
    t += one[0].size + (one->name[0] == 'n');    // 21
    struct Item *order[2] = { &a, &b };
    qsort(order, 2, sizeof(order[0]), by_size);
    t += order[0]->size;                         // 2

    set_functions(malloc, free);
    char *p = allocate(4);
    if (!p) return 1;
    p[0] = 1;
    t += p[0];                                   // 1
    release(p);
    relabel(1);
    t += label[0] == 'y';                        // 1
    ++*count;
    t += *count;                                 // 6
    const char *found = "a b a";
    while ((found = strstr(found, "a")) != NULL) {
        t += found[0] == 'a' ? 1 : 0;            // 2
        found = found + 1;
    }
    int v[2] = { 4, 5 };
    *v += 1;                                     // The same for `*`
    return t - 1 + (*v == 5) - (*(v + 1) == 5);
}
