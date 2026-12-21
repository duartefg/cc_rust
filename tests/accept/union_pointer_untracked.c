// expect-exit: 5
// Union members share memory, so the checker does not track a pointer stored in one:
// storing it there hands ownership over, as storing through a pointer does. It is not
// freed automatically, so freeing it by hand is not a double free.
void *malloc(unsigned long size);
void free(void *p);

union Slot {
    int *ptr;
    long bits;
};

int main(void) {
    union Slot s;
    int *p = malloc(sizeof(int));
    if (!p) return 1;
    *p = 5;
    s.ptr = p;
    int v = *s.ptr;
    free(s.ptr);
    return v;
}
