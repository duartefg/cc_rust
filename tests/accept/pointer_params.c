// expect-exit: 12
void *malloc(int size);
void free(void *p);
int *id(int *p) {
    return p;
}

void set(int *out, int v) {
    int local = v;
    *out = local;
}

int main() {
    int x = 2;
    int *q = id(&x);
    int **qq = &q;
    set(&x, 10);
    return **qq + 2;
}
