int printf(const char *fmt, int vowels, int digits);

int main(void) {
    const char *msg = "Rust + C 2026!";
    int vowels = 0;
    int digits = 0;

    for (int i = 0; msg[i] != '\0'; i++) {
        char c = msg[i];
        if (c == ' ' || c == '!' || c == '+') {
            continue;
        }
        if (c >= '0' && c <= '9') {
            digits++;
            continue;
        }
        switch (c) {
            case 'a':
            case 'e':
            case 'i':
            case 'o':
            case 'u':
            case 'A':
            case 'E':
            case 'I':
            case 'O':
            case 'U':
                vowels++;
                break;
            default:
                break;
        }
    }

    printf("Vowels = %d, Digits = %d\n", vowels, digits);
    return 0;
}
