#include "arena.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Noreturn void out_of_memory(void) {
    fputs("cc_rust: out of memory\n", stderr);
    exit(1);
}

void arena_init(Arena *arena, size_t block_size) {
    arena->head = NULL;
    arena->default_block_size = block_size > 0 ? block_size : ARENA_DEFAULT_BLOCK_SIZE;
    arena->total_allocated = 0;
}

static size_t align_up(size_t value, size_t align) {
    return (value + (align - 1)) & ~(align - 1);
}

void *arena_alloc_aligned(Arena *arena, size_t size, size_t align) {
    if (size == 0) return NULL;
    if (align == 0) align = _Alignof(max_align_t);

    ArenaBlock *block = arena->head;
    size_t aligned_offset = block ? align_up(block->used, align) : 0;

    if (!block || aligned_offset + size > block->capacity) {
        size_t cap = arena->default_block_size;
        if (size + align > cap) cap = size + align;

        ArenaBlock *new_block = xmalloc(sizeof(ArenaBlock) + cap);

        new_block->capacity = cap;
        new_block->used = 0;
        new_block->next = arena->head;
        arena->head = new_block;   // The arena owns it now
        arena->total_allocated += cap;

        block = arena->head;
        aligned_offset = 0;
    }

    void *ptr = (char *)block->data + aligned_offset;
    block->used = aligned_offset + size;
    return ptr;
}

void *arena_vec_push(Arena *arena, ArenaVec *vec, size_t elem_size, size_t align) {
    if (vec->len == vec->cap) {
        size_t cap = vec->cap ? vec->cap * 2 : 8;
        void *grown = arena_alloc_aligned(arena, cap * elem_size, align);
        if (vec->len > 0) memcpy(grown, vec->data, vec->len * elem_size);
        vec->data = grown;
        vec->cap = cap;
    }
    return (char *)vec->data + vec->len++ * elem_size;
}

void *arena_calloc(Arena *arena, size_t count, size_t elem_size, size_t align) {
    size_t total = count * elem_size;
    void *ptr = arena_alloc_aligned(arena, total, align);
    if (ptr) memset(ptr, 0, total);
    return ptr;
}

void arena_reset(Arena *arena) {
    for (ArenaBlock *b = arena->head; b != NULL; b = b->next) {
        b->used = 0;
    }
}

void arena_free(Arena *arena) {
    ArenaBlock *b = arena->head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    arena->head = NULL;
    arena->total_allocated = 0;
}

static uint32_t fnv1a_hash(const char *data, size_t length) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; i++) {
        hash ^= (uint8_t)data[i];
        hash *= 16777619u;
    }
    return hash == 0 ? 1 : hash;
}

void interner_init(StringInterner *interner, size_t initial_capacity) {
    size_t cap = 64;
    while (cap < initial_capacity) cap *= 2;

    interner->entries = xcalloc(cap, sizeof(InternEntry));
    interner->capacity = cap;
    interner->count = 0;
    arena_init(&interner->str_arena, ARENA_DEFAULT_BLOCK_SIZE);
}

static void interner_grow(StringInterner *interner) {
    size_t new_cap = interner->capacity * 2;
    InternEntry *new_entries = xcalloc(new_cap, sizeof(InternEntry));
    size_t mask = new_cap - 1;

    for (size_t i = 0; i < interner->capacity; i++) {
        InternEntry entry = interner->entries[i];
        if (!entry.str) continue;

        size_t idx = entry.hash & mask;
        while (new_entries[idx].str != NULL) {
            idx = (idx + 1) & mask;
        }
        new_entries[idx] = entry;
    }

    free(interner->entries);
    interner->entries = new_entries;
    interner->capacity = new_cap;
}

InternedStr intern_slice(StringInterner *interner, const char *start, size_t length) {
    if (interner->count * 4 >= interner->capacity * 3) {
        interner_grow(interner);
    }

    uint32_t hash = fnv1a_hash(start, length);
    size_t mask = interner->capacity - 1;
    size_t idx = hash & mask;

    for (;;) {
        InternEntry *entry = &interner->entries[idx];
        if (entry->str == NULL) {
            char *copy = arena_alloc_aligned(&interner->str_arena, length + 1, 1);
            memcpy(copy, start, length);
            copy[length] = '\0';

            entry->str = copy;
            entry->length = (uint32_t)length;
            entry->hash = hash;
            interner->count++;
            return copy;
        }

        if (entry->hash == hash && entry->length == length &&
            memcmp(entry->str, start, length) == 0) {
            return entry->str;
        }

        idx = (idx + 1) & mask;
    }
}

InternedStr intern_cstr(StringInterner *interner, const char *cstr) {
    return intern_slice(interner, cstr, strlen(cstr));
}

void interner_free(StringInterner *interner) {
    free(interner->entries);
    interner->entries = NULL;
    interner->capacity = 0;
    interner->count = 0;
    arena_free(&interner->str_arena);
}
