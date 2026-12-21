// expect-exit: 42
// Borrows that overlap, where the called function can do no harm
#include <stdio.h>
struct Node { int key, next; };
struct Table { struct Node *node; int size, last; };
static struct Node *find(struct Table *t, int key) { return &t->node[key % t->size]; }
static struct Node *free_slot(struct Table *t) { while (t->last > 0) { if (t->node[--t->last].key == 0) return &t->node[t->last]; } return NULL; }
static int sum(int *a, int *b) { return *a + *b; }          // Only reads
static char *trim(char *s, char *end) { while (end > s && end[-1] == ' ') *--end = 0; return s; }
static char *colon(const char *s) { while (*s && *s != ':') s++; return (char *)s; }
static int length(struct Table *given) {
    struct Table own = { NULL, 5, 0 };
    if (!given) given = &own;
    int n = given->size;
    return given != &own ? n : -n;
}
int main(void) {
    struct Node nodes[4] = { { 1, 0 }, { 2, 0 }, { 0, 0 }, { 4, 0 } };
    struct Table t = { nodes, 4, 4 };
    struct Node *at = find(&t, 1), *slot = free_slot(&t);
    if (!slot) return 1;
    slot->key = at->key + 1;                                // 3
    int x = 10, n = sum(&x, &x) + nodes[2].key;             // 23
    char line[] = "ab  :cd";
    char *start = line, *end = colon(start);
    *end = 0;
    char *name = trim(start, end), *value = end + 1;
    n += (name[2] == 0) + (value[0] == 'c');                // 25
    return n + length(&t) - length(NULL) + 8;               // 42
}
