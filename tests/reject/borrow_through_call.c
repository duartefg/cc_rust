// expect-error: cannot assign to `x` because it is borrowed
void *malloc(int size);
void free(void *p);

// A returned pointer may borrow from any pointer argument (like lifetime elision)
int *pick(int *a, int *b) {
    return a;
}

int main() {
    int x = 1;
    int y = 2;
    int *m = pick(&x, &y);
    x = 5;
    return *m;
}
