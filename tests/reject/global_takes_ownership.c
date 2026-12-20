// expect-error: use of moved pointer `p`
// expect-note: value moved here
// Storing an owned pointer in a global moves it there: the local no longer owns it.
void *malloc(int size);
int *cache;

int main() {
    int *p = malloc(sizeof(int));
    if (!p) return 1;
    cache = p;
    *p = 7;
    return 0;
}
