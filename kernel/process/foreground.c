#include <sonia/abi.h>
#include "process.h"
#include "console.h"
#include "fs.h"
#include "settings.h"
#include "heap.h"
#include "machine.h"
#include "pages.h"

volatile bool process_active, process_cancel;

struct descriptor {
    struct descriptor *next;
    struct file *file;
    long id;
};

static struct descriptor *files;
static struct node *directory;
static bool options;
static uintptr_t heap_end;
static long next_id;
static const char *argument;
static char requested[SONIA_PATH_BYTES];

const char *launch_path(void) { return requested; }

enum launch_result launch(struct node *cwd, struct node *program, const char *arg, unsigned *status) {
    size_t size;
    const unsigned char *data = fs_image(program, &size);
    if (!data || process_active) return BAD_IMAGE;
    if (!user_begin()) return NO_MEMORY;
    uintptr_t entry;
    enum launch_result result = elf_load(data, size, &entry);
    if (result != LAUNCHED) goto done;
    for (uintptr_t p = USER_STACK - STACK_BYTES; p < USER_STACK; p += PAGE_SIZE) {
        if (!user_page(p, true, false)) {
            result = NO_MEMORY;
            goto done;
        }
    }
    directory = cwd;
    options = fs_tool(program) && program == fs_find(cwd, "/system/options");
    argument = arg ? arg : "";
    heap_end = HEAP_BASE;
    next_id = 1;
    process_active = true;
    int code = user_enter(entry, USER_STACK);
    process_active = false;
    process_cancel = false;
    if (code == -1) result = USER_FAULT;
    else if (code == -2) result = INTERRUPTED;
    else if (code == -3) result = REPLACE_PROCESS;
    else *status = code;
    while (files) {
        struct descriptor *d = files;
        files = d->next;
        fs_close(d->file);
        kfree(d);
    }
done:
    user_end();
    return result;
}

static long resize(size_t size) {
    if (size > HEAP_END - HEAP_BASE) return SONIA_MEMORY;
    uintptr_t end = HEAP_BASE + ((size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1ul));
    if (end > heap_end && (end - heap_end) / PAGE_SIZE > pages_free()) return SONIA_MEMORY;
    for (uintptr_t p = heap_end; p < end; p += PAGE_SIZE) {
        if (!user_page(p, true, false)) {
            while (p > heap_end) user_release(p -= PAGE_SIZE);
            return SONIA_MEMORY;
        }
    }
    while (heap_end > end) user_release(heap_end -= PAGE_SIZE);
    heap_end = end;
    return HEAP_BASE;
}

static long file_error(enum result r) {
    switch (r) {
    case OK: return 0;
    case READ_ONLY: return SONIA_DENIED;
    case MISSING: return SONIA_MISSING;
    case IO_ERROR: return SONIA_IO;
    case EXISTS: return SONIA_EXISTS;
    case BUSY: return SONIA_BUSY;
    case NOT_DIR: return SONIA_NOT_DIR;
    case IS_DIR: return SONIA_IS_DIR;
    case NO_SPACE: return SONIA_FULL;
    default: return SONIA_INVALID;
    }
}

static long open_file(const char *path, uintptr_t mode) {
    if (mode > SONIA_REPLACE || next_id == INT64_MAX) return SONIA_INVALID;
    struct descriptor *d = kmalloc(sizeof *d);
    if (!d) return SONIA_MEMORY;
    enum result r = mode == SONIA_REPLACE
        ? fs_replace_open(directory, path, &d->file)
        : fs_open(directory, path, mode == SONIA_READ_WRITE, &d->file);
    if (r != OK) {
        kfree(d);
        return file_error(r);
    }
    d->id = next_id++;
    d->next = files;
    files = d;
    return d->id;
}

// Only one syscall can be in flight. Never pass a user pointer to the filesystem.
static char scratch[PAGE_SIZE];

static long copy_text(char *out, uintptr_t address, size_t size) {
    if (size && !user_buffer(address, size, false)) return SONIA_ADDRESS;
    const char *p = (const char *)address;
    for (size_t i = 0; i < size; ++i) {
        if (!p[i]) return SONIA_INVALID;
        out[i] = p[i];
    }
    out[size] = 0;
    return 0;
}

static long text_argument(uintptr_t address, size_t size) {
    if (size >= sizeof scratch) return SONIA_INVALID;
    return copy_text(scratch, address, size);
}

static long copy_string(uintptr_t address, size_t capacity, const char *text) {
    size_t n = 0;
    while (text[n]) ++n;
    if (n >= capacity) return SONIA_FULL;
    if (!user_buffer(address, n + 1, true)) return SONIA_ADDRESS;
    for (size_t i = 0; i <= n; ++i) ((char *)address)[i] = text[i];
    return n;
}

static long absolute_path(struct node *n, uintptr_t address) {
    size_t pos = sizeof scratch - 1;
    scratch[pos] = 0;
    if (n == fs_root()) scratch[--pos] = '/';
    while (n != fs_root()) {
        const char *name = fs_name(n);
        size_t len = 0;
        while (name[len]) ++len;
        if (pos <= len) return SONIA_FULL;
        while (len) scratch[--pos] = name[--len];
        scratch[--pos] = '/';
        n = fs_parent(n);
    }
    return copy_string(address, SONIA_PATH_BYTES, scratch + pos);
}

static long path_call(uint64_t number, uintptr_t a, size_t b, uintptr_t c) {
    static char path[SONIA_PATH_BYTES];
    long error = text_argument(a, b);
    if (error) return error;
    if (!b) return SONIA_INVALID;
    if (number == SONIA_MKDIR) return file_error(fs_create(directory, scratch, NULL));
    if (number == SONIA_REMOVE) return file_error(fs_remove(directory, scratch));
    if (number == SONIA_MOVE || number == SONIA_COPY || number == SONIA_SAVE) {
        if (c % _Alignof(struct sonia_value)) return SONIA_INVALID;
        if (!user_buffer(c, sizeof(struct sonia_value), false)) return SONIA_ADDRESS;
        const struct sonia_value *value = (const void *)c;
        for (size_t i = 0; i <= b; ++i) path[i] = scratch[i];
        if (number == SONIA_SAVE) {
            _Static_assert(SONIA_TEXT_MAX == FS_TEXT_MAX, "document capacity");
            size_t length = value->length;
            if (length > SONIA_TEXT_MAX) return SONIA_FULL;
            char *text = kmalloc(length + 1);
            if (!text) return SONIA_MEMORY;
            error = copy_text(text, (uintptr_t)value->data, length);
            if (!error) error = file_error(fs_create(directory, path, text));
            kfree(text);
            return error;
        }
        error = text_argument((uintptr_t)value->data, value->length);
        if (error) return error;
        if (number == SONIA_COPY) return file_error(fs_copy(directory, path, scratch));
        return file_error(fs_move(directory, path, scratch));
    }

    struct node *n = fs_find(directory, scratch);
    if (!n) return SONIA_MISSING;
    if (number == SONIA_PATH) return absolute_path(n, c);
    if (number == SONIA_STAT) {
        if (c % _Alignof(struct sonia_info)) return SONIA_INVALID;
        if (!user_buffer(c, sizeof(struct sonia_info), true)) return SONIA_ADDRESS;
        struct file_info info = fs_info(n);
        *(struct sonia_info *)c = (struct sonia_info){
            info.size, info.capacity, info.free_bytes, info.read_only
        };
        if (fs_directory(n)) return SONIA_DIRECTORY;
        return fs_program(n) ? SONIA_PROGRAM : SONIA_FILE;
    }
    if (number == SONIA_LAUNCH) {
        for (size_t i = 0; i <= b; ++i) requested[i] = scratch[i];
        user_leave(-3);
    }
    if (!fs_directory(n)) return SONIA_NOT_DIR;
    if (c % _Alignof(struct sonia_entry)) return SONIA_INVALID;
    if (!user_buffer(c, sizeof(struct sonia_entry), true)) return SONIA_ADDRESS;
    struct sonia_entry *entry = (void *)c;
    size_t index = entry->index;
    n = fs_first(n);
    while (n && index--) n = fs_next(n);
    if (!n) return 0;
    error = copy_string((uintptr_t)entry->name, sizeof entry->name, fs_name(n));
    if (error < 0) return error;
    if (fs_directory(n)) return SONIA_DIRECTORY;
    return fs_program(n) ? SONIA_PROGRAM : SONIA_FILE;
}

long system_call(uint64_t number, uintptr_t a, uintptr_t b, uintptr_t c) {
    long error;
    switch (number) {
    case SONIA_ARGUMENT: return copy_string(a, b, argument);
    case SONIA_PATH:
    case SONIA_LIST:
    case SONIA_MKDIR:
    case SONIA_REMOVE:
    case SONIA_COPY:
    case SONIA_STAT:
    case SONIA_MOVE:
    case SONIA_SAVE:
    case SONIA_LAUNCH: return path_call(number, a, b, c);
    case SONIA_EXIT: user_leave(a & 255);
    case SONIA_KEY: {
        int key;
        do key = a & SONIA_KEY_TIMED ? keyboard_read_timed() : keyboard_read();
        while (key == SONIA_SHIFT_TAP && !(a & SONIA_KEY_SHIFT_TAP));
        return key;
    }
    case SONIA_HEAP: return resize(a);
    case SONIA_DISPLAY: {
        if (!options) return SONIA_DENIED;
        if (a == SONIA_DISPLAY_GET) {
            struct sonia_display *info = (void *)b;
            if (!user_buffer(b, sizeof *info, true)) return SONIA_ADDRESS;
            *info = (struct sonia_display){console_width(), console_height(),
                console_text_size(), console_requested_size(), console_text_limit()};
            return 0;
        }
        if (b > UINT16_MAX || c > UINT16_MAX) return SONIA_INVALID;
        if (a == SONIA_DISPLAY_MODE) return file_error(set_resolution(b, c));
        if (a == SONIA_DISPLAY_TEXT) return file_error(set_text_size(b));
        return SONIA_INVALID;
    }
    case SONIA_COLUMNS: return console_columns();
    case SONIA_ROWS: return console_rows();
    case SONIA_CLEAR: clear(); return 0;
    case SONIA_POSITION:
        if (a >= console_columns() || b >= console_rows()) return SONIA_INVALID;
        position(a, b);
        return 0;
    case SONIA_CELL:
        if (a >= console_columns() || b >= console_rows() || (c & ~0x17ful)) return SONIA_INVALID;
        cell(a, b, c & 127, c & 256);
        return 0;
    case SONIA_PRINT:
    case SONIA_OPEN:
        error = text_argument(a, b);
        if (error) return error;
        if (number == SONIA_OPEN) return open_file(scratch, c);
        output(scratch);
        return b;
    case SONIA_CLOSE:
    case SONIA_SEEK:
    case SONIA_READ:
    case SONIA_WRITE: break;
    default: return SONIA_UNKNOWN;
    }
    struct descriptor **link = &files;
    while (*link && (uintptr_t)(*link)->id != a) link = &(*link)->next;
    struct descriptor *d = *link;
    if (!d) return SONIA_HANDLE;
    if (number == SONIA_CLOSE) {
        *link = d->next;
        fs_close(d->file);
        kfree(d);
        return 0;
    }
    if (number == SONIA_SEEK) return file_error(fs_seek(d->file, b));
    if (number == SONIA_READ) {
        if (c > sizeof scratch) return SONIA_INVALID;
        if (c && !user_buffer(b, c, true)) return SONIA_ADDRESS;
        size_t bytes = fs_read(d->file, scratch, c);
        for (size_t i = 0; i < bytes; ++i) ((char *)b)[i] = scratch[i];
        return bytes;
    }
    error = text_argument(b, c);
    if (error) return error;
    error = file_error(fs_write(d->file, scratch));
    if (error) return error;
    return c;
}
