// expect-exit: 42
// A file with `main` is the whole program, so a global pointer that is set and checked before
// the functions that use it are called needs no check in them: as in c4, which allocates its
// buffers at the top of `main`, or a library's `init()`. A call keeps the check unless the
// function may set the pointer to null; so do free(), memset() and stores through other
// pointers, which cannot reach a global whose address is never taken.
#include <stdlib.h>
#include <string.h>

char *text, *pos;            // Set at the top of main
static int *table;           // Set by init()
static char **names;         // Checked, then freed through
static void (*hook)(int);    // Set to a function, then called by a static function

static int sum;
static void add(int n) { sum += n; }

static int next(void) { return *pos++; }   // Only called once `pos` is set

static int lookup(int i) { return table[i]; }   // Only called after init()

static void init(void) {
    table = malloc(4 * sizeof(int));
    if (!table) exit(1);
    for (int i = 0; i < 4; i++) table[i] = i * 10;
}

static void run_hook(int n) { hook(n); }

static int count_names(void) {
    if (!names) return 0;
    int n = 0;
    while (names[n]) n++;
    for (int i = 0; i < n; i++) free(names[i]);   // `names` stays set
    memset(names, 0, sizeof(char *) * (size_t)n);
    char **other = names;
    other[0] = NULL;                               // Through another pointer
    return n + (names[0] == NULL);
}

int main(void) {
    if (!(pos = text = malloc(8))) return 1;      // Checked through the chain
    strcpy(text, "\x05\x07");
    init();
    hook = add;
    names = calloc(3, sizeof(char *));
    if (!names) return 1;
    names[0] = strdup("a");
    names[1] = strdup("b");
    int n = count_names();                         // 2 + 1
    run_hook(next());                              // 5
    run_hook(next());                              // 7
    int r = sum + lookup(2) + n;                   // 12 + 20 + 3
    free(text);
    free(table);
    free(names);
    return r + 7;
}
