// expect-error: this `#pragma pack` is not understood
// expect-error: this `#pragma pack` is not understood
// expect-error: `__attribute__((mode(XF)))` is not supported
#pragma pack(3)
#pragma pack(push, 2, 4, 8)
typedef float extended __attribute__((mode(XF)));
int main(void) { return 0; }
