// expect-exit: 9
// Heap pointers stored in struct fields (including nested structs) are freed at scope exit.
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };
struct Outer { char tag[8]; struct Buf in; char *name; };

int main() {
    struct Outer o;
    o.in.buf = malloc(4);
    if (!o.in.buf) return 1;
    o.name = malloc(2);
    if (!o.name) return 1;
    o.tag[0] = 4;
    *o.in.buf = 5;
    return o.tag[0] + *o.in.buf;
}
