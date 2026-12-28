#include "process.h"
#include "machine.h"
#include "pages.h"
#include "vm.h"

#define PRESENT 1ull
#define WRITE 2ull
#define USER 4ull
#define UNCACHED 0x18ull
#define NX (1ull << 63)
#define ADDRESS 0x000ffffffffff000ull
#define HEAP_SLOT 0xfffffe0000000000ull
#define SLOT_SIZE (1ull << 39)

extern char image_base[], text_start[], rodata_start[], data_start[];
extern char stack_guard[], stack_top[], fault_top[], emergency_top[];

static uintptr_t offset;
static uint64_t *root;

static uintptr_t physical(const void *page) {
    return (uintptr_t)page - offset;
}

static void *direct(uint64_t entry) {
    return (void *)(offset + (entry & ADDRESS));
}

static void invalidate(uintptr_t va) {
    __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory");
}

// path[0] is the leaf. Higher indices point to its successive parents.
static void prune(uint64_t **path, unsigned level, uintptr_t va) {
    for (; level < 4; ++level) {
        uint64_t *table = direct(*path[level]);
        for (unsigned i = 0; i < 512; ++i)
            if (table[i] & PRESENT) return;
        *path[level] = 0;
        invalidate(va);
        page_free(table);
    }
}

static bool walk(uintptr_t va, uint64_t **path, bool create) {
    uint64_t *table = root;
    for (int level = 3; level >= 0; --level) {
        unsigned index = (va >> (12 + 9 * level)) & 511;
        path[level] = &table[index];
        if (!level) break;
        if (!(table[index] & PRESENT)) {
            if (!create) return false;
            void *page = page_alloc();
            if (!page) {
                prune(path, level + 1, va);
                return false;
            }
            table[index] = physical(page) | PRESENT | WRITE | (va < USER_TOP ? USER : 0);
        }
        table = direct(table[index]);
    }
    return true;
}

static bool map(uintptr_t va, uintptr_t pa, uint64_t flags) {
    uint64_t *path[4];
    if (!walk(va, path, true) || (*path[0] & PRESENT)) return false;
    *path[0] = pa | flags | PRESENT;
    return true;
}

static void map_range(uintptr_t va, uintptr_t pa, size_t bytes, uint64_t flags) {
    if ((va | pa | bytes) % PAGE_SIZE || pa > ADDRESS || bytes > ADDRESS + PAGE_SIZE - pa)
        panic("mapping range");
    for (size_t i = 0; i < bytes; i += PAGE_SIZE)
        if (!map(va + i, pa + i, flags)) panic("boot mapping");
}

void vm_begin(uintptr_t direct_base, uintptr_t image_phys, uintptr_t image_virt) {
    uintptr_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    if ((cr4 & (1ul << 12)) || image_virt != (uintptr_t)image_base ||
        direct_base < 0xffff800000000000ull || direct_base >= HEAP_SLOT)
        panic("virtual layout");
    offset = direct_base;
    root = page_alloc();
    if (!root) panic("no root table");

    uintptr_t delta = image_virt - image_phys;
    for (uintptr_t va = image_virt; va < (uintptr_t)emergency_top; va += PAGE_SIZE) {
        if (va == (uintptr_t)stack_guard || va == (uintptr_t)stack_top ||
            va == (uintptr_t)fault_top) continue;
        uint64_t flags = NX;
        if (va >= (uintptr_t)text_start && va < (uintptr_t)rodata_start) flags = 0;
        if (va >= (uintptr_t)data_start) flags |= WRITE;
        map_range(va, va - delta, PAGE_SIZE, flags);
    }
}

void vm_add_ram(uintptr_t pa, size_t bytes) {
    if (pa >= HEAP_SLOT - offset || bytes > HEAP_SLOT - offset - pa)
        panic("direct map range");
    map_range(offset + pa, pa, bytes, WRITE | NX);
}

static void enable_protection(void) {
    uint32_t lo, hi;
    __asm__ volatile("cpuid" : "=a"(lo), "=d"(hi) : "a"(0x80000001u) : "rbx", "rcx");
    if (!(hi & (1u << 20))) panic("NX unavailable");
    const uint32_t efer = 0xc0000080;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(efer));
    __asm__ volatile("wrmsr" :: "a"((lo | (1u << 11)) & ~1u), "d"(hi), "c"(efer) : "memory");
    // Only the IDT gate is configured for entry from ring 3.
    __asm__ volatile("cpuid" : "=a"(lo), "=d"(hi) : "a"(1u) : "rbx", "rcx");
    if (hi & (1u << 11))
        __asm__ volatile("wrmsr" :: "a"(0u), "d"(0u), "c"(0x174u) : "memory");
    uintptr_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0 | (1ul << 16)) : "memory");
    // Clear PGE so even global translations from the loader are discarded.
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4 & ~((1ul << 7) | (1ul << 16))) : "memory");
    __asm__ volatile("mov %0, %%cr3" :: "r"(physical(root)) : "memory");
}

void vm_activate(uintptr_t framebuffer, size_t bytes) {
    uintptr_t start = framebuffer & ~(PAGE_SIZE - 1ul);
    if (start < offset || framebuffer >= HEAP_SLOT || bytes > HEAP_SLOT - framebuffer)
        panic("display mapping");
    size_t length = (framebuffer - start + bytes + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1ul);
    map_range(start, start - offset, length, WRITE | NX | UNCACHED);
    enable_protection();
    log_text("kernel paging active\n");
}

uintptr_t vm_heap_base(void) { return HEAP_SLOT + PAGE_SIZE; }
size_t vm_heap_capacity(void) { return SLOT_SIZE - 2 * PAGE_SIZE; }

static bool valid(uintptr_t start, size_t bytes) {
    uintptr_t end = vm_heap_base() + vm_heap_capacity();
    return bytes && !((start | bytes) % PAGE_SIZE) &&
           start >= vm_heap_base() && start < end && bytes <= end - start;
}

void vm_release(uintptr_t start, size_t bytes) {
    if (!valid(start, bytes)) panic("release range");
    for (uintptr_t va = start; va < start + bytes; va += PAGE_SIZE) {
        uint64_t *path[4];
        if (!walk(va, path, false) || !(*path[0] & PRESENT)) panic("unmapped release");
        void *page = direct(*path[0]);
        *path[0] = 0;
        invalidate(va);
        page_free(page);
        prune(path, 1, va);
    }
}

bool vm_commit(uintptr_t start, size_t bytes) {
    if (!valid(start, bytes) || bytes / PAGE_SIZE > pages_free()) return false;
    for (size_t i = 0; i < bytes; i += PAGE_SIZE) {
        void *page = page_alloc();
        if (!page || !map(start + i, physical(page), WRITE | NX)) {
            if (page) page_free(page);
            if (i) vm_release(start, i);
            return false;
        }
    }
    return true;
}

void vm_module(uintptr_t address, size_t length) {
    if (address < offset || address >= HEAP_SLOT || length > HEAP_SLOT - address)
        panic("module range");
    map_range(address, address - offset, (length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1ul), NX);
}

static uint64_t *kernel_root;

static void switch_root(uint64_t *next) {
    root = next;
    __asm__ volatile("mov %0, %%cr3" :: "r"(physical(next)) : "memory");
}

bool user_begin(void) {
    if (kernel_root) panic("nested execution");
    uint64_t *next = page_alloc();
    if (!next) return false;
    for (unsigned i = 256; i < 512; ++i) next[i] = root[i];
    kernel_root = root;
    switch_root(next);
    return true;
}

static void free_table(uint64_t *table, unsigned count, unsigned level) {
    for (unsigned i = 0; i < count; ++i) {
        if (!(table[i] & PRESENT)) continue;
        uint64_t *page = direct(table[i]);
        if (level) free_table(page, 512, level - 1);
        page_free(page);
    }
}

void user_end(void) {
    uint64_t *old = root;
    // Syscalls can create or prune the kernel heap's top-level entry.
    for (unsigned i = 256; i < 512; ++i) kernel_root[i] = old[i];
    switch_root(kernel_root);
    kernel_root = NULL;
    free_table(old, 256, 3);
    page_free(old);
}

void *user_page(uintptr_t address, bool write, bool execute) {
    if (!kernel_root || !address || address >= USER_TOP || address % PAGE_SIZE ||
        (write && execute)) return NULL;
    void *page = page_alloc();
    if (!page) return NULL;
    if (!map(address, physical(page), USER | (write ? WRITE : 0) | (execute ? 0 : NX))) {
        page_free(page);
        return NULL;
    }
    return page;
}

void user_release(uintptr_t address) {
    if (!kernel_root || address < HEAP_BASE || address >= HEAP_END || address % PAGE_SIZE)
        panic("user release");
    uint64_t *path[4];
    if (!walk(address, path, false) || !(*path[0] & USER)) panic("user mapping");
    void *page = direct(*path[0]);
    *path[0] = 0;
    invalidate(address);
    page_free(page);
    prune(path, 1, address);
}

bool user_buffer(uintptr_t address, size_t length, bool write) {
    if (!kernel_root || address >= USER_TOP || length > USER_TOP - address) return false;
    for (uintptr_t va = address & ~(PAGE_SIZE - 1ul); va < address + length; va += PAGE_SIZE) {
        uint64_t *path[4];
        if (!walk(va, path, false)) return false;
        uint64_t required = PRESENT | USER | (write ? WRITE : 0);
        for (unsigned i = 0; i < 4; ++i)
            if ((*path[i] & required) != required) return false;
    }
    return true;
}
