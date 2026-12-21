// expect-error: this `#pragma pack` is not understood
// expect-error: this `#pragma pack` is not understood
// expect-error: `__attribute__((mode(V4SF)))` is not supported
#pragma pack(3)
#pragma pack(push, 2, 4, 8)
typedef float vec __attribute__((mode(V4SF)));
int main(void) { return 0; }
