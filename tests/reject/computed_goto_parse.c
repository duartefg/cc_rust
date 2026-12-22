// expect-error: expected a label or `*` after `goto`
// `goto` followed by neither a label nor `*`
int main(void) {
    goto 5;
    return 0;
}
