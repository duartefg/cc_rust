// Global variables: constant initializers, .bss/.data, arrays, structs, shadowing,
// and pointers into and out of globals, compared with gcc's output.
int printf(const char *fmt, ...);
void *malloc(int size);
void free(void *p);

struct Point { int x; int y; };
typedef struct Point Point;

int counter;
int limit = 10 * 4 + 2;
char letter = 'A' + 2;
double ratio = 1.0 / 4;
float half = (float)1 / 2;
int mask = ~0 << 4;
int neg = -7 % 3;
int sz = sizeof(Point) * 3;
const char *greeting = "hi \"there\"\n";
char *nothing = 0;
int table[8];
Point origin;
Point path[3];
int *heap_buf;

int bump(void) {
    counter++;
    counter += 2;
    return counter;
}

int sum_table(void) {
    int s = 0;
    for (int i = 0; i < 8; i++) s += table[i];
    return s;
}

void move_to(Point *p, int x, int y) {
    p->x = x;
    p->y = y;
}

int *counter_addr(void) {
    return &counter;
}

char shared_text[8];
struct Labels { int n; char text[8]; } shared_labels;
char *text_of_global() { return shared_text; }
char *text_of_member() { return shared_labels.text; }
const char *text_through(const struct Labels *l) { return l->text; }

int main() {
    printf("init %d %d %c %.2f %.2f %d %d %d\n", counter, limit, letter, ratio, half, mask, neg, sz);
    const char *g = greeting;
    if (!g) return 1;
    printf("%s", g);
    if (nothing == 0) printf("nothing is null\n");
    bump();
    bump();
    printf("counter %d\n", counter);
    *counter_addr() = 100;
    printf("via pointer %d\n", counter);
    for (int i = 0; i < 8; i++) table[i] = i * i;
    printf("table %d %d\n", table[7], sum_table());
    origin.x = 3;
    move_to(&path[2], 5, 6);
    path[1] = path[2];
    printf("points %d %d %d %d\n", origin.x, origin.y, path[1].x, path[2].y);
    int counter = -1;   // shadows the global
    printf("shadow %d\n", counter);
    int *fresh = malloc(4 * sizeof(int));
    if (!fresh) return 1;
    fresh[3] = 9;
    heap_buf = fresh;                 // ownership moves into the global
    int *buf = heap_buf;              // read it back: must be checked for null
    if (!buf) return 1;
    printf("heap %d\n", buf[3]);
    free(buf);
    heap_buf = 0;
    limit = limit / 2;
    letter++;
    text_of_global()[0] = 'g';
    text_of_member()[1] = 'm';
    text_of_member()[0] = shared_text[0];
    printf("%s %s %s\n", text_of_global(), text_of_member(), text_through(&shared_labels));
    ratio *= 8;
    printf("after %d %c %.1f\n", limit, letter, ratio);
    return 0;
}
