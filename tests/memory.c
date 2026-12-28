#include "heap.h"
#include "machine.h"
#include "pages.h"
#include "vm.h"

#define CHECK(expr) do { if (!(expr)) panic(#expr); } while (0)

static void test_vm(void) {
    size_t before = pages_free();
    uintptr_t base = vm_heap_base();
    CHECK(!vm_commit(base - PAGE_SIZE, PAGE_SIZE));
    CHECK(!vm_commit(base + vm_heap_capacity(), PAGE_SIZE));
    CHECK(!vm_commit(base + 1, PAGE_SIZE));
    CHECK(!vm_commit(base, SIZE_MAX));
    CHECK(vm_commit(base + PAGE_SIZE, PAGE_SIZE));
    volatile uint64_t *existing = (void *)(base + PAGE_SIZE);
    *existing = 1234;
    size_t after = pages_free();
    CHECK(!vm_commit(base, 2 * PAGE_SIZE));
    CHECK(*existing == 1234 && pages_free() == after);
    vm_release(base + PAGE_SIZE, PAGE_SIZE);
    CHECK(pages_free() == before);

    // Force exhaustion during intermediate table creation and after one leaf.
    void **list = NULL;
    while (pages_free() > 3) {
        void **node = page_alloc();
        CHECK(node);
        *node = list;
        list = node;
    }
    CHECK(!vm_commit(base, PAGE_SIZE) && pages_free() == 3);
    CHECK(list);
    void **next = *list;
    page_free(list);
    list = next;
    CHECK(!vm_commit(base, 2 * PAGE_SIZE) && pages_free() == 4);
    while (list) {
        next = *list;
        page_free(list);
        list = next;
    }
    CHECK(pages_free() == before);
    CHECK(vm_commit(base, PAGE_SIZE * 513));
    volatile unsigned char *p = (void *)base;
    for (unsigned i = 0; i < 513; ++i) {
        CHECK(!p[i * PAGE_SIZE]);
        p[i * PAGE_SIZE] = i % 251;
    }
    for (unsigned i = 0; i < 513; ++i) CHECK(p[i * PAGE_SIZE] == i % 251);
    vm_release(base, PAGE_SIZE * 513);
    CHECK(pages_free() == before);
}

static void test_heap(void) {
    size_t before = pages_free();
    CHECK(!kmalloc(0) && !kmalloc(SIZE_MAX));
    kfree(NULL);
    unsigned char *a = kmalloc(1), *b = kmalloc(256), *c = kmalloc(257);
    volatile unsigned char *d = kmalloc(3 * PAGE_SIZE);
    CHECK(a && b && c && d);
    CHECK(!(((uintptr_t)a | (uintptr_t)b | (uintptr_t)c | (uintptr_t)d) % 16));
    *a = 17;
    d[3 * PAGE_SIZE - 1] = 93;
    kfree(b);
    kfree(c);
    unsigned char *joined = kmalloc(400);
    CHECK(joined == b);
    void *split = kmalloc(48);
    CHECK(split && (uintptr_t)split < (uintptr_t)d);
    CHECK(!kmalloc(pages_free() * PAGE_SIZE + PAGE_SIZE));
    CHECK(*a == 17 && d[3 * PAGE_SIZE - 1] == 93);
    kfree(joined);
    kfree(split);
    kfree((void *)d);
    CHECK(pages_free() == before - 4);
    kfree(a);
    CHECK(pages_free() == before);
}

extern char text_start[], rodata_start[], stack_guard[], stack_top[], fault_top[];

static void target(uintptr_t address) {
    log_text("target ");
    log_hex(address);
    log_text("\n");
}

_Noreturn void memory_test(void) {
    test_vm();
    test_heap();
    log_text("memory checks passed\n");
    uintptr_t address;
    switch (TEST_CASE) {
    case 1:
        __asm__ volatile("ud2");
        __builtin_unreachable();
    case 2: address = (uintptr_t)text_start; break;
    case 3: address = (uintptr_t)rodata_start; break;
    case 4: {
        unsigned char *code = kmalloc(1);
        CHECK(code);
        *code = 0xc3;
        target((uintptr_t)code);
        __asm__ volatile("jmp *%0" :: "r"(code) : "memory");
        __builtin_unreachable();
    }
    case 5:
        address = (uintptr_t)stack_guard + PAGE_SIZE;
        target(address - 8);
        __asm__ volatile("mov %0, %%rsp; pushq $0; ud2" :: "r"(address) : "memory");
        __builtin_unreachable();
    case 6: address = (uintptr_t)stack_top; break;
    case 7: address = (uintptr_t)fault_top; break;
    case 8: address = vm_heap_base() - PAGE_SIZE; break;
    case 9: address = vm_heap_base() + vm_heap_capacity(); break;
    case 10: {
        void *ptr = kmalloc(32);
        CHECK(ptr);
        address = (uintptr_t)ptr;
        *(volatile char *)ptr = 1;
        kfree(ptr);
        break;
    }
    case 11: address = 0; break;
    default: panic("test case");
    }
    target(address);
    __asm__ volatile("movb $1, (%0)" :: "r"(address) : "memory");
    panic("missing fault");
}
