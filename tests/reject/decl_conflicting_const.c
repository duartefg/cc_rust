// expect-error: conflicting types for `show`: declared as `void (const char*)`, now `void (char*)`
void show(const char *s);
void show(char *s);

int main(void) { return 0; }
