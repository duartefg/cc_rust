// expect-error: a global pointer can only be initialized to `0` or a string literal
int *where = (int *)0 + 1;

int main() {
    return 0;
}
