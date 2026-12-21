// <stdatomic.h>: atomic types, the generic functions and atomic_flag, also from four threads
#include <stdatomic.h>
#include <stdio.h>
#include <pthread.h>

static atomic_long total = 0;
static atomic_flag lock = ATOMIC_FLAG_INIT;
static long guarded;
static _Atomic(int *) top;

static void *work(void *arg) {
    long id = (long)arg;
    for (int i = 0; i < 20000; i++) {
        atomic_fetch_add_explicit(&total, id, memory_order_relaxed);
        while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {}
        guarded++;
        atomic_flag_clear_explicit(&lock, memory_order_release);
    }
    return NULL;
}

int main(void) {
    pthread_t t[4];
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, work, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    printf("%ld %ld\n", atomic_load(&total), guarded);

    atomic_int n;
    atomic_init(&n, 10);
    int expected = 10;
    _Bool ok = atomic_compare_exchange_strong(&n, &expected, 20);
    printf("%d %d %d\n", ok, expected, atomic_load_explicit(&n, memory_order_acquire));
    ok = atomic_compare_exchange_weak(&n, &expected, 30);
    printf("%d %d %d\n", ok, expected, n);
    printf("%d", atomic_exchange(&n, 5));
    printf(" %d", atomic_fetch_sub(&n, 2));
    printf(" %d", atomic_fetch_or(&n, 8));
    printf(" %d", atomic_fetch_and(&n, 9));
    printf(" %d", atomic_fetch_xor(&n, 3));
    printf(" %d\n", n);
    atomic_store_explicit(&n, -1, memory_order_release);
    atomic_uint u = 7;
    u += 3;
    atomic_bool b = 0;
    b = 1;
    int cells[3] = {1, 2, 3};
    atomic_store(&top, cells);
    int *old = atomic_exchange(&top, cells + 2);
    printf("%d %u %d %d %d\n", n, u, b, *old, atomic_is_lock_free(&total));
    atomic_thread_fence(memory_order_seq_cst);
    atomic_signal_fence(memory_order_seq_cst);
    printf("%d %d\n", ATOMIC_INT_LOCK_FREE, (int)sizeof(atomic_flag));
    return 0;
}
