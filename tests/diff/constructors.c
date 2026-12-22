// `__attribute__((constructor))` functions run before `main`, and `destructor` ones after it
// returns, ordered by their priorities as in gcc: lower first for constructors, and the
// other way for destructors. The attribute may be on a prototype only.
#include <stdio.h>
#include <stdlib.h>

static int order[8];
static int count;
static int *table;

__attribute__((constructor)) static void make_table(void) {
    table = malloc(4 * sizeof(int));
    if (!table) exit(1);
    for (int i = 0; i < 4; i++) table[i] = i * i;
    order[count++] = 1;
}

__attribute__((__constructor__(200))) void early(void) {
    order[count++] = 200;
}

static void late(void) __attribute__((constructor(300)));
static void late(void) {
    order[count++] = 300;
}

void announce(void) __attribute__((destructor));

void announce(void) {
    printf("destructor without a priority, count %d\n", count);
}

__attribute__((destructor(150))) static void free_table(void) {
    if (table) printf("destructor 150: %d\n", table[3]);
    free(table);
}

__attribute__((destructor(250))) static void first_destructor(void) {
    printf("destructor 250\n");
}

static void at_exit(void) {
    printf("atexit handler\n");
}

int main(void) {
    for (int i = 0; i < count; i++) printf("%d ", order[i]);
    if (table) printf("| %d\n", table[2]);
    atexit(at_exit);
    return 0;
}
