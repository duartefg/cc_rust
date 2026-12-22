// Compiled together with ../files_together.c
#include <stdlib.h>

struct Item {
    int value;
};

void on_event(void);

// May return null
struct Item *find_item(int key) {
    if (key < 0) return NULL;
    struct Item *it = malloc(sizeof *it);
    if (!it) return NULL;
    it->value = key;
    return it;
}

void run_events(void) {
    on_event();
}
