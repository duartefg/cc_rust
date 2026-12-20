// expect-error: use of moved pointer `h`
// expect-note: value moved here
void *malloc(int size);
void free(void *p);
void give(int **out) {
    int *h = malloc(4);
    *out = h;
    *h = 2;
}

int main() {
    return 0;
}
