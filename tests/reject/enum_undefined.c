// expect-error: `enum Later` is used without a definition before it
// expect-error: `enum Inner` is used without a definition before it
int size = sizeof(enum Later);
enum Later { X };

int main(void) {
    { enum Inner { INNER = 1 }; }
    enum Inner i = 1;
    return i;
}
