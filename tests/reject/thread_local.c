// expect-error: `shared` was declared not thread-local, and is thread-local here
// expect-error: `mine` was declared thread-local, and is not here
// expect-error: `mine` was declared thread-local, and is not here
// expect-error: the initializer of global `where` is not a constant
int shared;
__thread int shared;
__thread int mine;
extern int mine;
__thread int tls_value = 1;
int *where = &tls_value;          // Each thread's copy is elsewhere: not a constant address
int main(void) {
    extern int mine;
    return *where;
}
