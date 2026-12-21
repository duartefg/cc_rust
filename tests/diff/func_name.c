// `__func__`, and `assert`, which uses it. Pointers as integers, and functions declared
// through a typedef.
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int binary_fn(int, int);
typedef void handler_fn(const char *);
extern binary_fn add;
static binary_fn sub, mul;
handler_fn on_event, on_event;

struct Node { char tag; struct Node *next; double value[3]; };
int table[4];
uintptr_t where = (uintptr_t)&table[2];
size_t offset = (size_t)&((struct Node *)0)->next;
char room[(size_t)&((struct Node *)0)->value[1]];
static long as_long = (long)table;

#define LOG(msg) printf("%s: %s\n", __func__, msg)

int add(int a, int b) { assert(a < 1000); return a + b; }
static int sub(int a, int b) { return a - b; }
static int mul(int a, int b) { LOG("called"); return a * b; }
void on_event(const char *what) { LOG(what); }

static int is_aligned(const void *p, size_t n) { return ((uintptr_t)p & (n - 1)) == 0; }

int main(void) {
    printf("%s %zu %zu %c\n", __func__, sizeof __func__, strlen(__FUNCTION__), __func__[1]);
    const char *name = __func__;
    printf("%s\n", name);
    binary_fn *ops[3] = { add, sub, mul };
    for (int i = 0; i < 3; i++) printf("%d\n", ops[i](7, 5));
    on_event("event");
    assert(add(1, 2) == 3 && "adds");

    printf("%d %d %zu %zu\n", where == (uintptr_t)(table + 2), as_long == (long)&table[0], offset, sizeof room);
    char *p = (char *)&table[1];
    printf("%d %d\n", is_aligned(p, 4), is_aligned(p + 1, 2));
    printf("%lu\n", (unsigned long)((uintptr_t)&table[3] - (uintptr_t)&table[1]));
    unsigned long bits = (unsigned long)p;
    printf("%d %d\n", (uintptr_t)NULL == 0, (bits >> 2) << 2 == bits);
    return 0;
}
