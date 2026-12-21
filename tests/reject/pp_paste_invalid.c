// expect-error: pasting `+` and `/` does not give a valid token
#define glue(a, b) a ## b

int main(void) {
    int x = 4;
    return x glue(+, /) 2;
}
