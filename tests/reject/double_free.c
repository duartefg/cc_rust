// expect-error: double free of pointer `p` (value already freed)
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    free(p);
    free(p);
    return 0;
}
