#ifndef COMPILER_ARENA_H
#define COMPILER_ARENA_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

// Heap memory for the compiler's own tables, outside the arenas. Running out of memory stops
// the compiler with a message, so these never return null. They are `static inline` so that
// the safety checks, which look at one file at a time, see their bodies in every file that
// uses them, and so know that the caller owns what they return, as it owns what `malloc`
// returns. A size of 0 asks for 1 byte, as `malloc(0)` may return null.
_Noreturn void out_of_memory(void);

static inline void *xmalloc(size_t size) {
    void *p = malloc(size ? size : 1);
    if (!p) out_of_memory();
    return p;
}

static inline void *xcalloc(size_t count, size_t size) {
    void *p = calloc(count ? count : 1, size ? size : 1);
    if (!p) out_of_memory();
    return p;
}

static inline void *xrealloc(void *old, size_t size) {
    void *p = realloc(old, size ? size : 1);
    if (!p) out_of_memory();
    return p;
}

#define ARENA_DEFAULT_BLOCK_SIZE (64 * 1024)

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t capacity;
    size_t used;
    max_align_t data[];
} ArenaBlock;

typedef struct {
    ArenaBlock *head;
    size_t default_block_size;
    size_t total_allocated;
} Arena;

void arena_init(Arena *arena, size_t block_size);
void *arena_alloc_aligned(Arena *arena, size_t size, size_t align);
void *arena_calloc(Arena *arena, size_t count, size_t elem_size, size_t align);
void arena_reset(Arena *arena);
void arena_free(Arena *arena);

#define ARENA_NEW(arena, Type) \
    ((Type *)arena_calloc((arena), 1, sizeof(Type), _Alignof(Type)))

#define ARENA_ARRAY(arena, Type, count) \
    ((Type *)arena_calloc((arena), (count), sizeof(Type), _Alignof(Type)))

// Growable array living in an arena: outgrown buffers stay in the arena until it is
// freed, and `data` can be kept as the final array, so no copy is needed.
typedef struct {
    void *data;
    size_t len;
    size_t cap;
} ArenaVec;

void *arena_vec_push(Arena *arena, ArenaVec *vec, size_t elem_size, size_t align);

// `ARENA_VEC_PUSH(arena, vec, Type) = value;` appends one element
#define ARENA_VEC_PUSH(arena, vec, Type) \
    (*(Type *)arena_vec_push((arena), &(vec), sizeof(Type), _Alignof(Type)))

// Canonical deduplicated string pointer (pointer equality == string equality)
typedef const char *InternedStr;

typedef struct {
    const char *str;
    uint32_t length;
    uint32_t hash;
} InternEntry;

typedef struct {
    InternEntry *entries;
    size_t capacity;
    size_t count;
    Arena str_arena;
} StringInterner;

void interner_init(StringInterner *interner, size_t initial_capacity);
InternedStr intern_slice(StringInterner *interner, const char *start, size_t length);
InternedStr intern_cstr(StringInterner *interner, const char *cstr);
void interner_free(StringInterner *interner);

#endif // COMPILER_ARENA_H
