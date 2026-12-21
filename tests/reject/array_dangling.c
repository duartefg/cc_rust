// expect-error: use of dangling pointer `p`: `inner` is no longer in scope
// expect-error: use of pointer `q` which may dangle: `buf` is out of scope on some paths
// expect-error: dangling pointer: cannot store address of stack variable `local` into outliving pointer `out`
// expect-error: dangling pointer: cannot store address of stack variable `local` into outliving pointer `h`
// Pointers into an array do not outlive it, however they were made.
struct Holder { const char *text; };

void give(char **out, struct Holder *h) {
    char local[4];
    local[0] = 0;
    *out = local;
    h->text = local + 1;
}

int main(int argc, char **argv) {
    const char *p;
    {
        char inner[4];
        inner[1] = 'a';
        p = inner + 1;
    }
    char *q = argv[0];
    if (argc > 1) {
        char buf[4];
        buf[0] = 0;
        q = &buf[2];
    }
    return *p + *q;
}
