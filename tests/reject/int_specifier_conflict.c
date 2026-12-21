// expect-error: a type cannot be both `signed` and `unsigned`
int main() {
    signed unsigned int x = 1;
    return x;
}
