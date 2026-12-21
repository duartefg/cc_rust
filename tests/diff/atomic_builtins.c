// gcc's atomic built-ins, `__atomic_*` and `__sync_*`, on every integer size, on pointers, and
// generic ones on a struct of 4 bytes, compared with gcc. Then four threads count with
// them, and take turns through a lock made with `__atomic_test_and_set`.
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>

#define TEST(T, fmt)                                                                              \
    static void test_##T(void) {                                                                  \
        T v = (T)100, e = (T)7, w;                                                                \
        printf(#T ":");                                                                           \
        printf(" " fmt, __atomic_load_n(&v, __ATOMIC_SEQ_CST));                                   \
        __atomic_store_n(&v, (T)-3, __ATOMIC_RELEASE);                                            \
        printf(" " fmt, v);                                                                       \
        printf(" " fmt, __atomic_exchange_n(&v, (T)5, __ATOMIC_ACQ_REL));                         \
        bool ok = __atomic_compare_exchange_n(&v, &e, (T)9, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED); \
        printf(" %d " fmt " " fmt, ok, e, v);                                                     \
        e = (T)5;                                                                                 \
        ok = __atomic_compare_exchange_n(&v, &e, (T)-9, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);   \
        printf(" %d " fmt " " fmt, ok, e, v);                                                     \
        printf(" " fmt, __atomic_fetch_add(&v, 20, __ATOMIC_SEQ_CST));                            \
        printf(" " fmt, __atomic_add_fetch(&v, 3, __ATOMIC_SEQ_CST));                             \
        printf(" " fmt, __atomic_fetch_sub(&v, 50, __ATOMIC_SEQ_CST));                            \
        printf(" " fmt, __atomic_sub_fetch(&v, 1, __ATOMIC_SEQ_CST));                             \
        printf(" " fmt, __atomic_fetch_and(&v, (T)0x5a, __ATOMIC_SEQ_CST));                       \
        printf(" " fmt, __atomic_or_fetch(&v, (T)0x81, __ATOMIC_SEQ_CST));                        \
        printf(" " fmt, __atomic_xor_fetch(&v, (T)0xff, __ATOMIC_SEQ_CST));                       \
        printf(" " fmt, __atomic_fetch_nand(&v, (T)0x3c, __ATOMIC_SEQ_CST));                      \
        printf(" " fmt, __atomic_nand_fetch(&v, (T)0x0f, __ATOMIC_SEQ_CST));                      \
        printf(" " fmt, __atomic_fetch_or(&v, (T)2, __ATOMIC_SEQ_CST));                           \
        printf(" " fmt, __atomic_and_fetch(&v, (T)0x77, __ATOMIC_SEQ_CST));                       \
        printf(" " fmt, __atomic_fetch_xor(&v, (T)1, __ATOMIC_SEQ_CST));                          \
        printf(" " fmt, __sync_fetch_and_add(&v, 2));                                             \
        printf(" " fmt, __sync_sub_and_fetch(&v, 4));                                             \
        printf(" %d", __sync_bool_compare_and_swap(&v, v, (T)11));                                \
        printf(" " fmt, __sync_val_compare_and_swap(&v, (T)1, (T)12));                            \
        printf(" " fmt, __sync_val_compare_and_swap(&v, (T)11, (T)13));                           \
        printf(" " fmt, __sync_lock_test_and_set(&v, (T)14));                                     \
        __sync_lock_release(&v);                                                                  \
        printf(" " fmt, v);                                                                       \
        T in = (T)-21, out;                                                                       \
        __atomic_store(&v, &in, __ATOMIC_SEQ_CST);                                                \
        __atomic_load(&v, &out, __ATOMIC_SEQ_CST);                                                \
        printf(" " fmt, out);                                                                     \
        in = (T)33;                                                                               \
        __atomic_exchange(&v, &in, &w, __ATOMIC_SEQ_CST);                                         \
        printf(" " fmt " " fmt, w, v);                                                            \
        e = (T)1; in = (T)44;                                                                     \
        ok = __atomic_compare_exchange(&v, &e, &in, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);        \
        printf(" %d " fmt, ok, e);                                                                \
        ok = __atomic_compare_exchange(&v, &e, &in, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);        \
        printf(" %d " fmt "\n", ok, v);                                                           \
    }

TEST(int8_t, "%d")
TEST(uint8_t, "%u")
TEST(int16_t, "%d")
TEST(uint16_t, "%u")
TEST(int32_t, "%d")
TEST(uint32_t, "%u")
TEST(int64_t, "%lld")
TEST(uint64_t, "%llu")

struct Pair { int16_t a, b; };
static int counter;
static long *slot;

static long total;
static int lock;
static long guarded;

static void *work(void *arg) {
    long step = (long)arg;
    for (int i = 0; i < 20000; i++) {
        __atomic_fetch_add(&total, step, __ATOMIC_RELAXED);
        while (__atomic_test_and_set(&lock, __ATOMIC_ACQUIRE)) {}
        guarded++;
        __atomic_clear(&lock, __ATOMIC_RELEASE);
    }
    return NULL;
}

int main(void) {
    test_int8_t(); test_uint8_t(); test_int16_t(); test_uint16_t();
    test_int32_t(); test_uint32_t(); test_int64_t(); test_uint64_t();
    bool flag = false;
    printf("%d", __atomic_test_and_set(&flag, __ATOMIC_SEQ_CST));
    printf(" %d", __atomic_test_and_set(&flag, __ATOMIC_SEQ_CST));
    __atomic_clear(&flag, __ATOMIC_SEQ_CST);
    printf(" %d\n", flag);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    __sync_synchronize();
    struct Pair p = {1, 2}, q = {3, 4}, r;
    __atomic_exchange(&p, &q, &r, __ATOMIC_SEQ_CST);
    printf("%d %d %d %d\n", p.a, p.b, r.a, r.b);
    long x = 5, y = 6;
    long *old = __atomic_exchange_n(&slot, &x, __ATOMIC_SEQ_CST);
    printf("%d", old == NULL);
    long *mine = &x;
    printf(" %d", __atomic_compare_exchange_n(&slot, &mine, &y, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
    printf(" %ld", *__atomic_load_n(&slot, __ATOMIC_ACQUIRE));
    char *cp = (char *)&x;
    printf(" %d", (int)(__atomic_add_fetch(&cp, 3, __ATOMIC_SEQ_CST) - (char *)&x));
    printf(" %d %d", __atomic_always_lock_free(sizeof(long), 0), __atomic_is_lock_free(16, 0));
    int now = __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
    printf(" %d %d\n", now, counter);
    pthread_t t[4];
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, work, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    printf("%ld %ld\n", total, guarded);
#if __has_builtin(__atomic_fetch_add) && __has_builtin(__sync_synchronize) && __ATOMIC_SEQ_CST == 5
    printf("has\n");
#endif
    return 0;
}
