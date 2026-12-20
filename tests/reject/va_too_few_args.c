// expect-error: this function takes at least 1 argument(s) but 0 argument(s) were supplied
int printf(const char *fmt, ...);

int main() {
    return printf();
}
