// expect-error: there is no label `nowhere` in this function
// expect-error: `goto *` needs a pointer, not `int`
// expect-error: `goto *` needs a label whose address `&&label` takes
// expect-error: `&&label` can only be used in a function
// Labels as values used wrongly: the address of a label the function lacks, `goto *` of a
// number, `goto *` where no label's address is taken, and `&&label` outside a function
void *outside = &&start;

static int unknown(void) {
    void *p = &&nowhere;
    goto *p;
    return 0;
}

static int number(int n) {
    void *p = &&done;
    if (n) goto *p;
    goto *n;
done:
    return 1;
}

static int no_labels(void *p) {
    goto *p;
    return 0;
}

int main(void) {
    return unknown() + number(1) + no_labels(0);
}
