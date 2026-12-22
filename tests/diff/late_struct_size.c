// Pointers to a struct or union written before it is defined, directly or through a
// typedef, in members, globals and parameters: once the type is complete, `sizeof *p`,
// `p + n`, `p[i]`, `p++` and `p - q` use its size, as in mujs's `J->stack`
#include <stdio.h>
#include <stdlib.h>

typedef union Value Value;
typedef struct State State;
struct State { Value *stack, *top; struct Node *first; const struct Node *last; };
struct Node *spare;

static int count(const struct Node *from, const struct Node *to);

union Value { struct { char pad[15]; char type; } t; double d; };
struct Node { int id; double weight; char name[12]; };

static int count(const struct Node *from, const struct Node *to) {
    return (int)(to - from);
}

int main(void) {
    State s;
    s.stack = calloc(8, sizeof *s.stack);
    if (!s.stack) return 1;
    s.top = s.stack + 3;
    s.stack[2].d = 2.5;
    s.top[0] = s.stack[2];
    s.top++;
    printf("value %zu, top at %td, top[-1] = %.1f\n", sizeof *s.top, s.top - s.stack, s.top[-1].d);

    struct Node nodes[5];
    for (int i = 0; i < 5; i++) {
        nodes[i].id = i * 7;
        nodes[i].weight = i / 2.0;
        snprintf(nodes[i].name, sizeof nodes[i].name, "node-%d", i);
    }
    s.first = nodes;
    s.last = &nodes[4];
    spare = s.first + 1;
    spare += 2;
    struct Node *picked = spare;
    if (!picked) return 2;
    printf("node %zu, %d apart, spare %d %s %.1f, last %s\n", sizeof *s.first,
           count(s.first, s.last), picked->id, picked->name, (picked - 1)->weight, s.last->name);
    free(s.stack);
    return 0;
}
