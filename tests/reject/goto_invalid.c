// expect-error: there is no label `nowhere` in this function
// expect-error: label `twice` is already defined in this function
// expect-error: a value of type `struct Unknown` cannot be written out
struct Unknown;
int main(void) {
    int x = 0;
    goto nowhere;
twice:
    x = 1;
twice:
    (void)(struct Unknown){ 1 };
    return x;
}
void other(void) { nowhere_else: ; }
