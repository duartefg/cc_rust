// Anonymous struct and union members and flexible array members, against gcc
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

struct Value {
    int kind;
    union {
        long i;
        double d;
        struct { short lo, hi; };
        char bytes[8];
    };
    const struct { int fixed; };
    struct { int x; struct { int y; union { int z; float w; }; }; } named;
    char tail;
};

struct Message {
    int length;
    char kind;
    char text[];
};
struct Table { short n; struct { long key; double value; } rows[]; };
struct Grid { int n; int cells[][3]; };

typedef struct { union { struct { int a, b; }; long both; }; } Packed;

struct Holder { int n; struct { int *data; int count; }; };

struct Value make(int kind) {
    struct Value v;
    v.kind = kind;
    v.i = 0;
    if (kind == 1) v.d = 2.5;
    else { v.lo = 3; v.hi = 4; }
    v.named.x = 1; v.named.y = 2; v.named.z = 3;
    v.tail = 't';
    return v;
}

long total(const struct Table *t) {
    long sum = 0;
    for (int i = 0; i < t->n; i += 1) sum += t->rows[i].key;
    return sum;
}

int main(void) {
    printf("%zu %zu %zu %zu %zu\n", sizeof(struct Value), offsetof(struct Value, hi),
           offsetof(struct Value, bytes[3]), offsetof(struct Value, fixed), offsetof(struct Value, named.w));
    printf("%zu %zu %zu %zu\n", sizeof(struct Message), offsetof(struct Message, text),
           sizeof(struct Table), offsetof(struct Table, rows[2].value));
    printf("%zu %zu\n", sizeof(struct Grid), sizeof(Packed));

    struct Value v = make(1);
    printf("%.1f %d %c\n", v.d, v.named.z, v.tail);
    struct Value w = make(2);
    struct Value *p = &w;
    p->hi += 10;
    p->named.y = 20;
    printf("%d %d %ld %d %d\n", p->lo, p->hi, p->i, p->bytes[2], w.named.y);

    Packed k;
    k.both = 0;
    k.a = 1;
    k.b = 1;
    printf("%ld\n", k.both);

    struct Message *m = malloc(sizeof(struct Message) + 6);
    if (!m) return 1;
    m->length = 5;
    m->kind = 'k';
    for (int i = 0; i < 5; i += 1) m->text[i] = 'a' + i;
    m->text[5] = 0;
    printf("%s %d %c\n", m->text, m->length, m->kind);

    struct Table *t = malloc(sizeof(struct Table) + 3 * sizeof(t->rows[0]));
    if (!t) return 1;
    t->n = 3;
    for (int i = 0; i < 3; i += 1) { t->rows[i].key = i * 100; t->rows[i].value = i / 2.0; }
    printf("%ld %.1f\n", total(t), t->rows[1].value);

    struct Grid *g = malloc(sizeof(struct Grid) + 2 * sizeof(g->cells[0]));
    if (!g) return 1;
    g->cells[1][2] = 7;
    printf("%d\n", g->cells[1][2]);

    // Owned through an anonymous member, moved with the struct, freed once
    struct Holder h;
    h.n = 1;
    h.count = 1;
    h.data = malloc(sizeof(int));
    if (!h.data) return 1;
    *h.data = 9;
    struct Holder moved = h;
    if (moved.data) printf("%d %d\n", *moved.data, moved.count);
    return 0;
}
