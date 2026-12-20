// Explicit casts and sizeof, compared with gcc's output.
int printf(const char *fmt, ...);
void *malloc(int size);
void free(void *p);
struct Pair { int a; double b; };
typedef struct Pair Pair;

int sum(const int *xs, int n) {
    int s = 0;
    for (int i = 0; i < n; i++) s += xs[i];
    return s;
}

int main() {
    // numeric casts
    double d = 3.99;
    int i = (int)d;
    char c = (char)300;
    double q = (double)7 / 2;
    float f = (float)1 / 3;
    int neg = (int)-2.7;
    printf("num %d %d %.2f %.4f %d %d\n", i, c, q, f, neg, (int)'A' + 1);

    // sizeof
    int arr[10];
    struct Pair pr;
    int *ip = 0;
    printf("sizeof %d %d %d %d %d %d %d %d %d %d\n",
           sizeof(int), sizeof(char), sizeof(double), sizeof(float), sizeof(int *),
           sizeof arr, sizeof(arr) / sizeof(arr[0]), sizeof(struct Pair), sizeof pr.b, sizeof(Pair));
    printf("sizeof2 %d %d %d\n", sizeof "hello", sizeof(int[3]), sizeof *ip);

    // malloc with cast + sizeof, auto-freed
    int n = 5;
    int *xs = (int *)malloc(n * sizeof(int));
    if (xs == (void *)0) return 1;
    for (int k = 0; k < n; k++) xs[k] = k * k;
    printf("heap %d\n", sum(xs, n));

    // pointer reinterpretation: bytes of an int
    int word = 0x01020304;
    char *bytes = (char *)&word;
    printf("bytes %d %d\n", bytes[0], bytes[3]);
    void *vp = (void *)&word;
    int *back = (int *)vp;
    printf("back %d\n", *back == word);

    // array to pointer cast
    char buf[8];
    buf[0] = 'x';
    char *bp = (char *)buf;
    printf("buf %c\n", *bp);

    // const added explicitly, and (void)
    const int *view = (const int *)xs;
    printf("view %d\n", view[2]);
    (void)n;
    (void)sizeof(n++);
    printf("n %d\n", n);
    return 0;
}
