#include "block.h"
#include "vm.h"
#include "heap.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "fs.h"
#include "machine.h"
#include "pages.h"

_Noreturn void panic(const char *message) {
    fprintf(stderr, "%s\n", message);
    abort();
}

void log_text(const char *text) { (void)text; }

// Model contiguous virtual addresses while charging the real test page pool.
static _Alignas(PAGE_SIZE) unsigned char arena[32 * PAGE_SIZE];
static void *frames[32];

uintptr_t vm_heap_base(void) { return (uintptr_t)arena; }
size_t vm_heap_capacity(void) { return sizeof arena; }

bool vm_commit(uintptr_t start, size_t bytes) {
    if (bytes / PAGE_SIZE > pages_free()) return false;
    for (size_t i = 0; i < bytes; i += PAGE_SIZE) {
        size_t index = (start - vm_heap_base() + i) / PAGE_SIZE;
        assert(index < 32 && !frames[index]);
        frames[index] = page_alloc();
    }
    return true;
}

void vm_release(uintptr_t start, size_t bytes) {
    for (size_t i = 0; i < bytes; i += PAGE_SIZE) {
        size_t index = (start - vm_heap_base() + i) / PAGE_SIZE;
        assert(index < 32 && frames[index]);
        page_free(frames[index]);
        frames[index] = NULL;
    }
}

static void memory_test(void) {
    static _Alignas(PAGE_SIZE) unsigned char pool[20 * PAGE_SIZE];
    pages_add(pool, PAGE_SIZE * 16);
    pages_add(pool + PAGE_SIZE * 16, PAGE_SIZE * 4);
    assert(pages_free() == 18);
    void *pages[18];
    for (int i = 0; i < 18; ++i) {
        pages[i] = page_alloc();
        assert(pages[i] && (uintptr_t)pages[i] % PAGE_SIZE == 0);
        for (int j = 0; j < i; ++j) assert(pages[i] != pages[j]);
        memset(pages[i], 0xaf, PAGE_SIZE);
    }
    assert(!page_alloc());
    page_free(pages[10]);
    static char text[PAGE_SIZE + 1];
    memset(text, 'x', PAGE_SIZE);
    assert(fs_create(fs_root(), "/tmp/x", text) == NO_SPACE);
    assert(!fs_find(fs_root(), "/tmp/x") && pages_free() == 1);
    unsigned char *again = page_alloc();
    assert(again == pages[10]);
    for (int i = 0; i < PAGE_SIZE; ++i) assert(!again[i]);
    for (int i = 0; i < 18; ++i) page_free(pages[i]);
    assert(pages_free() == 18);
}

static void heap_test(void) {
    size_t before = pages_free();
    unsigned char *slots[48] = {0};
    size_t sizes[48] = {0};
    uint32_t seed = 31;
    for (unsigned step = 0; step < 5000; ++step) {
        seed = seed * 1664525u + 1013904223u;
        unsigned i = (seed >> 16) % 48;
        if (slots[i]) {
            for (size_t j = 0; j < sizes[i]; ++j) assert(slots[i][j] == i + 1);
            kfree(slots[i]);
            slots[i] = NULL;
        } else {
            sizes[i] = 1 + seed % 6200;
            slots[i] = kmalloc(sizes[i]);
            if (slots[i]) {
                assert((uintptr_t)slots[i] % 16 == 0);
                memset(slots[i], i + 1, sizes[i]);
            }
        }
    }
    for (unsigned i = 0; i < 48; ++i) kfree(slots[i]);
    assert(pages_free() == before);
}

static unsigned char disk[16][SECTOR_BYTES];
static bool fail_write;

static bool read_sector(uint32_t index, void *buf) {
    assert(index < 16);
    memcpy(buf, disk[index], SECTOR_BYTES);
    return true;
}

static bool write_sector(uint32_t index, const void *buf) {
    assert(index < 16);
    if (fail_write && index % 8 == 0) return false;
    memcpy(disk[index], buf, SECTOR_BYTES);
    return true;
}

static bool flush(void) { return true; }

static void files_test(void) {
    static const struct block_device device = {16, read_sector, write_sector, flush};
    assert(fs_mount(NULL) == IO_ERROR);
    assert(fs_mount(&device) == INVALID);
    memcpy(disk[0], "SNIAFS01", 8);
    disk[0][8] = 1;
    uint32_t checksum = 0x6ad118b1;
    memcpy(disk[0] + 24, &checksum, sizeof checksum);
    assert(fs_mount(&device) == OK);
    assert(!fs_preferences().width);
    assert(fs_set_preferences((struct preferences){1024, 768, 0}) == OK);
    assert(fs_preferences().width == 1024);
    struct node *home = fs_find(fs_root(), "/user");
    size_t available = pages_free();
    assert(fs_create(home, "a", NULL) == OK);
    assert(fs_create(home, "a/b", NULL) == OK);
    assert(fs_create(home, "a/b/file", "first") == OK);
    assert(fs_create(home, "a/b/file", "second") == OK);
    assert(fs_move(home, "a", "a/b/c") == INVALID);
    assert(fs_move(home, "a/b/file", "/system/x") == READ_ONLY);
    assert(fs_remove(home, "a/b") == BUSY);
    assert(fs_move(home, "a/b/file", "../tmp/f") == OK);
    struct file *f;
    assert(fs_open(home, "/tmp/f", false, &f) == OK);
    char buf[32] = {0};
    assert(fs_read(f, buf, sizeof buf) == 6 && !strcmp(buf, "second"));
    fs_close(f);
    assert(fs_remove(home, "/tmp/f") == OK);
    assert(fs_remove(home, "a/b") == OK);
    assert(fs_remove(home, "a") == OK);
    assert(pages_free() == available);
    char large[4096];
    memset(large, 'x', sizeof large - 1);
    large[4095] = 0;
    assert(fs_create(home, "overflow", large) == NO_SPACE);
    assert(!fs_find(home, "overflow"));
    assert(fs_create(home, "/tmp/src", NULL) == OK);
    assert(fs_create(home, "/tmp/src/empty", "") == OK);
    assert(fs_create(home, "/tmp/src/large", large) == OK);
    size_t before_copy = pages_free();
    // Exhaust frames so the next multi-page buffer fails during cloning.
    void *reserved[18];
    for (size_t i = 0; i < before_copy; ++i) reserved[i] = page_alloc();
    assert(fs_copy(home, "/tmp/src", "/tmp/partial") == NO_SPACE);
    assert(!fs_find(home, "/tmp/partial"));
    for (size_t i = 0; i < before_copy; ++i) page_free(reserved[i]);
    struct file_info info = fs_info(home);
    assert(info.capacity == 7 * SECTOR_BYTES && info.free_bytes == info.capacity);
    assert(fs_copy(home, "/tmp/src", "duplicate") == NO_SPACE);
    assert(!fs_find(home, "duplicate") && fs_info(home).free_bytes == info.free_bytes);
    assert(fs_info(fs_find(home, "/tmp/src/large")).size == 4095);
    assert(pages_free() == before_copy);
    assert(fs_create(home, "/tmp/src/first", "data") == OK);
    assert(fs_move(home, "/tmp/src/large", "large") == NO_SPACE);
    assert(!strcmp(fs_name(fs_first(fs_find(home, "/tmp/src"))), "first"));
    assert(fs_remove(home, "/tmp/src/first") == OK);
    assert(fs_remove(home, "/tmp/src/large") == OK);
    assert(fs_copy(home, "/tmp/src", "duplicate") == OK);
    assert(!fs_directory(fs_find(home, "duplicate/empty")));
    assert(fs_info(home).size == 1 && fs_info(home).free_bytes < info.free_bytes);
    assert(fs_remove(home, "duplicate/empty") == OK);
    assert(fs_remove(home, "duplicate") == OK);
    assert(fs_remove(home, "/tmp/src/empty") == OK);
    assert(fs_remove(home, "/tmp/src") == OK);
    assert(pages_free() == available && fs_info(home).free_bytes == info.capacity);
    assert(fs_create(home, "stable", "old") == OK);
    assert(fs_open(home, "stable", true, &f) == OK);
    fail_write = true;
    assert(fs_write(f, "new") == IO_ERROR);
    assert(fs_write(f, "new") == READ_ONLY);
    assert(fs_info(home).read_only);
    assert(fs_copy(home, "stable", "/tmp/rescue") == OK);
    assert(fs_info(fs_find(home, "/tmp/rescue")).size == 3);
    assert(fs_read(f, buf, sizeof buf) == 3 && !memcmp(buf, "old", 3));
    fs_close(f);
    assert(fs_create(home, "/tmp/test", "ok") == OK);
    assert(fs_remove(home, "/tmp/test") == OK);
}

bool video_mode(unsigned width, unsigned height) {
    (void)width;
    (void)height;
    return false;
}

static void console_test(void) {
    static uint32_t pixels[400][648];
    pixels[0][639] = pixels[0][640] = 0xffffff;
    console_init((struct display){&pixels[0][0], 640, 400, 648, 0xffffff});
    assert(pixels[0][639] == 0 && pixels[0][640] == 0xffffff);
    assert(pixels[7][0] == 0xffffff);
    cell(1, 1, ' ', true);
    assert(pixels[8][8] == 0xffffff);
    assert(console_rows() == 50);
    assert(!console_resize(1280, 720) && console_width() == 640);
    position(79, 49);
    output("a");
    assert(cursor_row() == 49 && pixels[0][8] == 0xffffff && pixels[8][8] == 0);
    clear();
    assert(cursor_row() == 0 && pixels[0][8] == 0);
    assert(console_set_text_size(16));
    assert(console_columns() == 40 && console_rows() == 25);
    position(39, 24);
    output("x");
    assert(cursor_column() == 0 && cursor_row() == 24);
    assert(pixels[399][640] == 0);
    assert(console_set_text_size(0) && console_columns() == 80);
}

int main(void) {
    memory_test();
    heap_test();
    files_test();
    console_test();
    puts("Pages, heap, mounts, disk rollback and terminal passed");
}
