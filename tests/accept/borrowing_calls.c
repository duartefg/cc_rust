// expect-exit: 42
// Functions that only use a heap pointer leave it with the caller, who can go on using it.
// It is freed once: by hand, at the end of its scope, or by whoever gets it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Item { int id; char *name; struct Item *next; };
static struct Item *items;

static char *duplicate(const char *s) {
    char *copy = malloc(strlen(s) + 1);
    if (copy) strcpy(copy, s);
    return copy;
}
static char *joined(const char *a, const char *b) {
    char *out = malloc(strlen(a) + strlen(b) + 1);
    if (!out) return NULL;
    strcpy(out, a);
    return strcat(out, b);              // The caller owns it
}
static void upper(char *s) { for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32; }
static void both(char *s) { upper(s); s[0] = '<'; }
static int count(char *s, char c) { int n = 0; while (*s) n += *s++ == c; return n; }
static char *after(char *s, char c) { while (*s && *s != c) s++; return *s ? s + 1 : s; }
static int even(char *s);
static int odd(char *s) { return *s ? even(s + 1) : 0; }
static int even(char *s) { return *s ? odd(s + 1) : 1; }
static void init(struct Item *it, int id) { memset(it, 0, sizeof *it); it->id = id; }
static void add(struct Item *it) { it->next = items; items = it; }     // Keeps it
static void dispose(char *s) { if (s) free(s); }                       // Frees it

int main(void) {
    int total = 0;
    char *text = duplicate("key=value");
    if (!text) return 1;
    upper(text);
    both(text);
    total += count(text, 'E');                      // 2
    char *value = after(text, '=');
    value[0] = 'w';
    total += (int)strlen(value);                    // 7
    total += strcmp(text, "<EY=wALUE") == 0;        // 8
    total += odd(text);                             // 9
    free(text);

    char *buf = malloc(32);                         // Freed at the end of `main`
    if (!buf) return 1;
    sprintf(buf, "%d-%d", 12, 34);
    char *dash = strchr(buf, '-');
    if (dash) total += (int)(dash - buf);           // 11
    memset(buf, 'x', 5);
    memmove(buf + 1, buf, 4);
    total += buf[4] == 'x';                         // 12

    char *both_words = joined("ab", "cd");
    if (!both_words) return 1;
    total += (int)strlen(both_words);               // 16
    dispose(both_words);

    for (int i = 0; i < 3; i++) {
        struct Item *it = malloc(sizeof *it);
        if (!it) return 1;
        init(it, i + 1);
        it->id *= 4;
        add(it);
    }
    for (struct Item *it = items; it;) {
        struct Item *next = it->next;
        total += it->id;                            // 40
        free(it);
        it = next;
    }
    char *tail = NULL;
    char *kept = malloc(4);
    if (!kept) return 1;
    tail = strcpy(kept, "ab");                      // `tail` ends with `kept`
    total += (int)strlen(tail);                     // 42
    return total;
}
