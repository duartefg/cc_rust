// expect-error: `__attribute__((cleanup))` is not supported
[[gnu::cleanup(release)]] typedef int v4;
int main(void) { return 0; }
