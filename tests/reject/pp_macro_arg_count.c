// expect-error: macro `add` takes 2 arguments, but 1 was given
#define add(a, b) ((a) + (b))

int main(void) {
    return add(1);
}
