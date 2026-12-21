// A function the checker knows nothing about (here called through a pointer), whose result
// cannot keep the address of a local, going by types: an error struct filled in through a
// pointer, as in yyjson's `unsafe_yyjson_ptr_getx(val, path, len, &err)`, where the result's
// type has no member that could point to one. A `void *` or `char *` member, and a member
// pointing to the same struct, do not count for a typed struct.
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

typedef union { uint64_t u64; const char *str; void *ptr; size_t ofs; } Payload;
typedef struct Val { uint64_t tag; Payload uni; struct Val *next; } Val;
typedef struct { uint32_t code; const char *msg; size_t pos; } PtrErr;
typedef struct Node { int v; struct Node *next; } Node;

static Val *val_get_impl(const Val *val, const char *path, size_t len, PtrErr *err);
static Node *node_find_impl(Node *head, const int *key, size_t *steps);
static Val *(*const val_get)(const Val *, const char *, size_t, PtrErr *) = val_get_impl;
static Node *(*const node_find)(Node *, const int *, size_t *) = node_find_impl;

static Val *lookup(Val *root, const char *path, size_t len) {
    PtrErr err;
    return val_get(root, path, len, &err);
}

static Node *find(Node *head, int key) {
    size_t steps = 0;
    return node_find(head, &key, &steps);
}

static Val *val_get_impl(const Val *val, const char *path, size_t len, PtrErr *err) {
    err->code = 0;
    err->msg = NULL;
    err->pos = len;
    return path[0] == '/' ? val->next : NULL;
}

static Node *node_find_impl(Node *head, const int *key, size_t *steps) {
    while (head && head->v != *key) {
        head = head->next;
        ++*steps;
    }
    return head;
}

int main(void) {
    Val b = { 2, { 0 }, NULL }, a = { 1, { 0 }, &b };
    Node n2 = { 7, NULL }, n1 = { 5, &n2 };
    Val *v = lookup(&a, "/x", 2);
    Node *n = find(&n1, 7);
    printf("%d %d %d\n", v ? (int)v->tag : -1, n ? n->v : -1, find(&n1, 9) == NULL);
    return 0;
}
