// `__thread`, `_Thread_local`: each thread has its own copy of the variable, at file scope,
// as a `static` local, and through `extern` in a block
#include <stdio.h>
#include <pthread.h>
__thread int counter = 10;
_Thread_local long table[4];
static __thread const char *label = "main";
extern __thread int later;
__thread int later = 7;
static int bump(void) {
    static __thread int calls;
    extern __thread int counter;
    calls++;
    counter += 1;
    return calls;
}
static void *worker(void *arg) {
    label = arg;
    for (int i = 0; i < 3; i++) bump();
    table[2] = counter * 100;
    int *mine = &counter;
    *mine += later;
    int n = bump();
    printf("%s %d %d %ld\n", label, n, counter, table[2]);
    return NULL;
}
int main(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, worker, "worker") != 0) return 1;
    pthread_join(t, NULL);
    bump();
    int n = bump();
    printf("%s %d %d %ld %d\n", label, n, counter, table[2], later);
    return 0;
}
