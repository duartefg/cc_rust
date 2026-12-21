// expect-error: cannot take the size of `int[]`
// expect-error: conflicting types for `letters`: declared as `char[]`, now `int[4]`
// expect-error: conflicting types for `pair`: declared as `int[2]`, now `int[3]`
// expect-error: an array needs a size here
extern int table[];
extern char letters[];
int letters[4];
extern int pair[];
extern int pair[2];
extern int pair[3];
int unknown[];

int main(void) {
    return (int)sizeof(table);
}
