// expect-exit: 3
void *malloc(int size);
void free(void *p);
int main() {
    int s = 0;
    for (int i = 0; i < 3; i++) {
        int t;
        t = i;
        s += t;
    }
    return s;
}
