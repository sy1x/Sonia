#include "pages.h"
#include "process.h"

struct elf_header {
    unsigned char ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, programs, sections;
    uint32_t flags;
    uint16_t size, stride, count, section_size, section_count, names;
} __attribute__((packed));

struct segment {
    uint32_t type, flags;
    uint64_t offset, address, physical, file_size, memory_size, alignment;
} __attribute__((packed));

enum { LOAD = 1, EXEC = 1, WRITE = 2, READ = 4 };

static uintptr_t floor_page(uintptr_t n) { return n & ~(PAGE_SIZE - 1ul); }

enum launch_result elf_load(const unsigned char *data, size_t size, uintptr_t *entry) {
    const struct elf_header *h = (const void *)data;
    static const unsigned char magic[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    if (size < sizeof *h) return BAD_IMAGE;
    for (unsigned i = 0; i < sizeof magic; ++i)
        if (h->ident[i] != magic[i]) return BAD_IMAGE;
    if (h->type != 2 || h->machine != 62 || h->version != 1 || h->size != sizeof *h ||
        h->stride != sizeof(struct segment) || h->programs < sizeof *h ||
        h->programs > size || h->count > (size - h->programs) / h->stride)
        return BAD_IMAGE;

    const struct segment *segments = (const void *)(data + h->programs);
    bool executable = false;
    uintptr_t limit = PAGE_SIZE;
    for (unsigned i = 0; i < h->count; ++i) {
        const struct segment *s = &segments[i];
        // Static images only. Allow inert metadata and a non-executable GNU stack.
        if (!s->type || s->type == 4 || s->type == 6 || s->type == 0x6474e550) continue;
        if (s->type == 0x6474e551 && !(s->flags & EXEC)) continue;
        if (s->type != LOAD || !(s->flags & READ) || (s->flags & ~7u) ||
            (s->flags & (WRITE | EXEC)) == (WRITE | EXEC)) return BAD_IMAGE;
        uint64_t a = s->alignment;
        if ((a && ((a & (a - 1)) || ((s->address ^ s->offset) & (a - 1)))) ||
            (s->address ^ s->offset) % PAGE_SIZE || s->offset > size ||
            s->file_size > size - s->offset || s->file_size > s->memory_size ||
            s->address >= HEAP_BASE || s->memory_size > HEAP_BASE - s->address)
            return BAD_IMAGE;
        if (!s->memory_size) continue;
        if (floor_page(s->address) < limit) return BAD_IMAGE;
        limit = s->address + s->memory_size;
        if ((s->flags & EXEC) && h->entry >= s->address &&
            h->entry - s->address < s->file_size) executable = true;
    }
    if (!executable) return BAD_IMAGE;

    for (unsigned i = 0; i < h->count; ++i) {
        const struct segment *s = &segments[i];
        if (s->type != LOAD || !s->memory_size) continue;
        uintptr_t end = s->address + s->memory_size;
        if ((end - floor_page(s->address) + PAGE_SIZE - 1) / PAGE_SIZE > pages_free())
            return NO_MEMORY;
        for (uintptr_t va = floor_page(s->address); va < end; va += PAGE_SIZE) {
            unsigned char *page = user_page(va, s->flags & WRITE, s->flags & EXEC);
            if (!page) return NO_MEMORY;
            uintptr_t start = va < s->address ? s->address : va;
            for (uintptr_t p = start; p < va + PAGE_SIZE && p < s->address + s->file_size; ++p)
                page[p - va] = data[s->offset + (p - s->address)];
        }
    }
    *entry = h->entry;
    return LAUNCHED;
}
