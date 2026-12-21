// expect-error: `__attribute__((vector_size))` is not supported
[[gnu::vector_size(16)]] typedef int v4;
int main(void) { return 0; }
