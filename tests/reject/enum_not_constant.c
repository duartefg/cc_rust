// expect-error: the enumerator value must be a constant
// expect-error: the enumerator value must be an integer
// expect-error: no integer type can hold every value of this enum
enum B { REAL = 1.5 };
enum C { NEGATIVE = -1, HUGE_ONE = 0xffffffffffffffff };

int main(void) {
    int limit = 4;
    enum A { FROM_VAR = limit };
    return 0;
}
