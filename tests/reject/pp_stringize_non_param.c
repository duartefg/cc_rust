// expect-error: `#` must be followed by a macro parameter
#define name_of(x) #y

int main(void) {
    return 0;
}
