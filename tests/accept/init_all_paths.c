// expect-exit: 9
void *malloc(int size);
void free(void *p);
int main() {
    int x;
    int c = 1;
    if (c) {
        x = 4;
    } else {
        x = 2;
    }
    int y;
    switch (x) {
        case 4: y = 5; break;
        default: y = 0; break;
    }
    return x + y;
}
