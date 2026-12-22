// Compiled together with ../files_together.c
#include <stdlib.h>
#include <string.h>

struct Item {
    int value;
    char *name;
};

// Allocators: the callers own what they return
char *make_buffer(size_t n) {
    char *p = malloc(n + 1);
    if (!p) exit(1);
    p[0] = '\0';
    return p;
}

struct Item *new_item(int value) {
    struct Item *it = malloc(sizeof *it);
    if (!it) exit(1);
    it->value = value;
    it->name = NULL;
    return it;
}

// Only reads what it gets
int item_value(struct Item *it) {
    return it->value;
}

// Returns a pointer into its argument
char *skip_spaces(char *s) {
    while (*s == ' ') s++;
    return s;
}

// A function with the same name as one in the other file, that frees what it gets: it is
// only for this file
static void release(char *p) {
    free(p);
}

void release_buffer(char *p) {
    release(p);
}
