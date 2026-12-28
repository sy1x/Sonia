#include "machine.h"
#include "pages.h"

// Each usable extent owns its bitmap. Reserved and firmware pages never enter it.
struct region {
    struct region *next;
    uintptr_t start;
    size_t count, hint;
    unsigned char used[];
};

static struct region *regions;
static size_t remaining;

void pages_add(void *base, size_t bytes) {
    size_t count = bytes / PAGE_SIZE;
    size_t metadata = (sizeof(struct region) + (count + 7) / 8 + PAGE_SIZE - 1) / PAGE_SIZE;
    if (count <= metadata) return;
    struct region *r = base;
    r->start = (uintptr_t)base + metadata * PAGE_SIZE;
    r->count = count - metadata;
    r->hint = 0;
    for (size_t i = 0; i < (r->count + 7) / 8; ++i) r->used[i] = 0;
    remaining += r->count;
    r->next = regions;
    regions = r;
}

void *page_alloc(void) {
    for (struct region *r = regions; r; r = r->next) {
        while (r->hint < r->count) {
            size_t i = r->hint++;
            unsigned mask = 1u << (i % 8);
            if (r->used[i / 8] & mask) continue;
            r->used[i / 8] |= mask;
            --remaining;
            unsigned char *p = (void *)(r->start + i * PAGE_SIZE);
            for (size_t j = 0; j < PAGE_SIZE; ++j) p[j] = 0;
            return p;
        }
    }
    return NULL;
}

void page_free(void *page) {
    uintptr_t p = (uintptr_t)page;
    for (struct region *r = regions; r; r = r->next) {
        if (p < r->start || p - r->start >= r->count * PAGE_SIZE) continue;
        size_t i = (p - r->start) / PAGE_SIZE;
        unsigned mask = 1u << (i % 8);
        if (p % PAGE_SIZE || !(r->used[i / 8] & mask)) break;
        r->used[i / 8] &= ~mask;
        if (i < r->hint) r->hint = i;
        ++remaining;
        return;
    }
    panic("invalid page release");
}

size_t pages_free(void) { return remaining; }
