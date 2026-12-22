// expect-error: only `signed` and `unsigned` can be combined with `__int128`
// `__int128` takes no other size
typedef long __int128 too_long;
int main(void) { return 0; }
