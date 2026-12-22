// gcc's labels as values: `&&label` is a label's address, and `goto *p;` jumps to it. A
// bytecode interpreter dispatches through a static table of them, as Lua's does with gcc.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PUSH, ADD, MUL, DUP, JNZ, DEC, PRINT, HALT };

static int run(const int *code) {
    static const void *const dispatch[] = { &&op_push, &&op_add, &&op_mul, &&op_dup, &&op_jnz, &&op_dec,
                                            &&op_print, &&op_halt };
    int stack[16];
    int sp = 0, pc = 0, steps = 0;
#define NEXT() do { steps++; goto *dispatch[code[pc++]]; } while (0)
    NEXT();
op_push:
    stack[sp++] = code[pc++];
    NEXT();
op_add:
    sp--;
    stack[sp - 1] += stack[sp];
    NEXT();
op_mul:
    sp--;
    stack[sp - 1] *= stack[sp];
    NEXT();
op_dup:
    stack[sp] = stack[sp - 1];
    sp++;
    NEXT();
op_jnz:
    if (stack[--sp]) pc = code[pc];
    else pc++;
    NEXT();
op_dec:
    stack[sp - 1]--;
    NEXT();
op_print:
    printf("%d\n", stack[sp - 1]);
    NEXT();
op_halt:
    return steps;
#undef NEXT
}

// Label addresses in a local array, compared, and with only one label
static int classify(int n) {
    void *targets[] = { &&zero, &&small, &&big };
    void *where = targets[n == 0 ? 0 : n < 10 ? 1 : 2];
    int same = where == &&small;
    goto *where;
zero:
    return 100 + same;
small:
    return 200 + same;
big:
    return 300 + same;
}

// Jumps that leave a block owning memory, which is freed on the way
static int sum_words(const char *const *words, int n) {
    static void *const next_word[] = { &&more, &&finished };
    int total = 0, i = 0;
more:
    {
        char *copy = malloc(strlen(words[i]) + 1);
        if (!copy) return -1;
        strcpy(copy, words[i]);
        total += (int)strlen(copy) * (copy[0] == 'a' ? 10 : 1);
        i++;
        goto *next_word[i >= n];
    }
finished:
    return total;
}

static int once(void) {
    void *p = &&only;
    goto *p;
only:
    return 7;
}

int main(void) {
    // 5! by a loop: acc n -> acc*n, n-1, until n is 0
    const int code[] = { PUSH, 1, PUSH, 5,           // acc n
                         DUP, JNZ, 8, HALT,          // 4: if n != 0 goto 8
                         DUP, PUSH, 0, ADD,          // 8: acc n n
                         PRINT, DEC, DUP, JNZ, 19, HALT, HALT,
                         HALT };
    printf("steps %d\n", run(code));
    const int square[] = { PUSH, 12, DUP, MUL, PRINT, HALT };
    printf("steps %d\n", run(square));
    printf("%d %d %d %d\n", classify(0), classify(3), classify(50), once());
    const char *const words[] = { "apple", "pie", "and", "custard" };
    printf("%d %d\n", sum_words(words, 4), sum_words(words, 1));
    return 0;
}
