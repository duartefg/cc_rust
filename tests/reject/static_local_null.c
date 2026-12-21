// expect-error: dereference of `cache`, which may be null
// expect-note: static pointer `cache` is null until it is set, and any function may reset it
// A `static` pointer starts out null and keeps what an earlier call left in it.
void *malloc(unsigned long size);

int main(void) {
    static int *cache;
    if (!cache) cache = malloc(sizeof(int));
    return *cache;
}
