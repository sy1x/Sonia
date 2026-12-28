#include "heap.h"
#include "machine.h"
#include "pages.h"
#include "vm.h"

enum { ALIGNMENT = 16 };

struct block {
    struct block *previous, *next;
    size_t size;
    bool available;
};

_Static_assert(sizeof(struct block) % ALIGNMENT == 0, "heap alignment");

// Blocks cover the arena in address order. The last block is always live.
static struct block *first, *last;
static size_t committed;

static size_t rounded(size_t size, size_t unit) {
    return (size + unit - 1) & ~(unit - 1);
}

static void split(struct block *block, size_t size) {
    if (block->size - size < sizeof *block + ALIGNMENT) return;
    struct block *rest = (void *)((uintptr_t)(block + 1) + size);
    rest->previous = block;
    rest->next = block->next;
    rest->size = block->size - size - sizeof *block;
    rest->available = true;
    rest->next->previous = rest;
    block->next = rest;
    block->size = size;
}

void *kmalloc(size_t bytes) {
    if (!bytes || bytes > vm_heap_capacity()) return NULL;
    size_t size = rounded(bytes, ALIGNMENT);
    for (struct block *b = first; b; b = b->next) {
        if (!b->available || b->size < size) continue;
        split(b, size);
        b->available = false;
        return b + 1;
    }

    uintptr_t base = vm_heap_base();
    uintptr_t start = last ? (uintptr_t)(last + 1) + last->size : base;
    size_t remaining = vm_heap_capacity() - (start - base);
    if (size > remaining || remaining - size < sizeof(struct block)) return NULL;
    size_t needed = rounded(start - base + sizeof(struct block) + size, PAGE_SIZE);
    if (needed > committed && !vm_commit(base + committed, needed - committed))
        return NULL;
    committed = needed;

    struct block *b = (void *)start;
    b->previous = last;
    b->next = NULL;
    b->size = size;
    b->available = false;
    if (last) last->next = b;
    else first = b;
    last = b;
    return b + 1;
}

static void join_next(struct block *b) {
    struct block *next = b->next;
    b->size += sizeof *b + next->size;
    b->next = next->next;
    if (b->next) b->next->previous = b;
    else last = b;
}

void kfree(void *pointer) {
    if (!pointer) return;
    struct block *b = first;
    while (b && b + 1 != pointer) b = b->next;
    if (!b || b->available) panic("invalid heap release");
    b->available = true;
    if (b->next && b->next->available) join_next(b);
    if (b->previous && b->previous->available) {
        b = b->previous;
        join_next(b);
    }
    if (b != last) return;

    last = b->previous;
    if (last) last->next = NULL;
    else first = NULL;
    size_t needed = rounded((uintptr_t)b - vm_heap_base(), PAGE_SIZE);
    if (needed < committed) vm_release(vm_heap_base() + needed, committed - needed);
    committed = needed;
}
