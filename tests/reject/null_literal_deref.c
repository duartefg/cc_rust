// expect-error: dereference of null pointer `p`
// expect-note: `p` is null because of this
int main() {
    int *p = 0;
    return *p;
}
