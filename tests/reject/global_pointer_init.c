// expect-error: a global pointer can only be initialized to `0`, a string literal or an address
int *where = (int *)0 + 1;

int main() {
    return 0;
}
