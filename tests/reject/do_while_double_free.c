// expect-error: double free of pointer `p` (value already freed)
// expect-error: use of moved pointer `q`
// The body of `do` may run again unless the condition is a constant 0.
void *malloc(unsigned long size);
void free(void *p);
void keep(char *p);

int main(int argc, char **argv) {
    char *p = malloc(4);
    do {
        free(p);
    } while (--argc);
    char *q = malloc(4);
    do {
        keep(q);
    } while (0);
    return q == 0;
}
