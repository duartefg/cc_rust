// expect-error: `extern` declarations inside functions are not supported yet
int main(void) {
    extern int shared;
    return shared;
}
