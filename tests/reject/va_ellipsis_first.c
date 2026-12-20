// expect-error: a variadic function needs at least one named parameter before `...`
int f(...);

int main() {
    return 0;
}
