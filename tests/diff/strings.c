// Character and string manipulation through pointers and char arrays.
int printf(const char *fmt, ...);

int str_len(const char *s) {
    int n = 0;
    while (s[n] != 0) n++;
    return n;
}

void reverse(char *s) {
    int i = 0;
    int j = str_len(s) - 1;
    while (i < j) {
        char t = s[i];
        s[i] = s[j];
        s[j] = t;
        i++;
        j--;
    }
}

int is_palindrome(const char *s) {
    int i = 0;
    int j = str_len(s) - 1;
    while (i < j) {
        if (s[i] != s[j]) return 0;
        i++;
        j--;
    }
    return 1;
}

void caesar(char *s, int shift) {
    for (int i = 0; s[i] != 0; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') {
            s[i] = 'a' + (c - 'a' + shift) % 26;
        } else if (c >= 'A' && c <= 'Z') {
            s[i] = 'A' + (c - 'A' + shift) % 26;
        }
    }
}

int count_words(const char *s) {
    int words = 0;
    int in_word = 0;
    for (int i = 0; s[i] != 0; i++) {
        if (s[i] == ' ' || s[i] == '\n' || s[i] == '\t') {
            in_word = 0;
        } else if (!in_word) {
            in_word = 1;
            words++;
        }
    }
    return words;
}

int atoi_simple(const char *s) {
    int sign = 1;
    int i = 0;
    int v = 0;
    if (s[0] == '-') {
        sign = -1;
        i = 1;
    }
    while (s[i] >= '0' && s[i] <= '9') {
        v = v * 10 + (s[i] - '0');
        i++;
    }
    return sign * v;
}

// A `\0` inside a string does not end it
const char *packed_words = "one\0two\0";

int main() {
    char buf[32];
    const char *src = "Hello, World";
    int n = str_len(src);
    for (int i = 0; i <= n; i++) buf[i] = src[i];
    reverse(buf);
    printf("reversed: %s (len %d)\n", buf, n);
    caesar(buf, 3);
    printf("caesar+3: %s\n", buf);
    caesar(buf, 23);
    printf("caesar+26: %s\n", buf);
    printf("palindromes: %d %d %d\n", is_palindrome("racecar"), is_palindrome("abca"), is_palindrome(""));
    printf("words: %d\n", count_words("  the quick\tbrown  fox\njumps "));
    printf("atoi: %d %d %d\n", atoi_simple("12345"), atoi_simple("-987"), atoi_simple("42abc"));
    const char *local_words = "three\0" "four";
    printf("nul inside: %s %s, %s %s, size %d\n", packed_words, packed_words + 4,
           local_words, local_words + 6, (int)sizeof "a\0b");
    return 0;
}
