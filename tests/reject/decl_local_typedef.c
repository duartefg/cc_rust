// expect-error: `typedef` declarations inside functions are not supported yet
int main(void) {
    typedef int Count;
    return 0;
}
