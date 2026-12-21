// expect-exit: 42
// Pointers into local arrays that end their work before the array does, and pointers
// that only pass by one: none of this dangles.
#include <stdio.h>
#include <string.h>

struct Buffer { char data[16]; int used; char *next; };

static char *skip_spaces(char *s) { while (*s == ' ') s++; return s; }
static const char *pick(const char *given) {
    char scratch[16];
    const char *p = scratch;
    strcpy(scratch, "tmp");
    int n = 0;
    while (*p) { p++; n++; }
    p = given;                        // No longer into `scratch`
    return n == 3 ? p : "none";
}
static size_t measure(const char *s) {
    char copy[32];
    char *end = copy;
    while (*s) *end++ = *s++;
    return end - copy;                // A number, not a pointer
}
static int last_value(void) {
    int values[4] = { 1, 2, 3, 4 };
    int *p = &values[3];
    return *p;
}
static const char *name_at(int i) {
    const char *names[3] = { "a", "b", "c" };
    return names[i];                  // The string outlives the array of pointers
}
static char *own_argument(char *s) { char *p = s; p = p + 1; return p; }
static struct Buffer fill(void) {
    struct Buffer b = { "abc", 3, NULL };
    return b;                         // Copied whole
}

int main(void) {
    int total = 0;
    char *p = NULL;
    for (int i = 0; i < 3; i++) {
        char line[16];
        sprintf(line, "  %d", i);
        p = skip_spaces(line);
        p = line + 2;                 // Set again in each round
        total += *p - '0';
    }
    if (strcmp(pick("given"), "given") == 0) total += 10;
    total += (int)measure("hello");
    total += last_value();
    total += name_at(1)[0] - 'a';
    char word[] = "xyz";
    total += *own_argument(word) - 'x';
    struct Buffer b = fill();
    b.next = b.data;
    total += b.used + (*b.next == 'a');
    char *text = word;
    const char *end = text + strlen(text);
    if (text < end) total += (int)(end - text);
    static char kept[8];
    p = kept;
    *p = 11;
    return total + kept[0];
}
