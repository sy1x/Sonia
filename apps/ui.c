#include "ui.h"

size_t length(const char *s) {
    size_t size = 0;
    while (s[size]) ++size;
    return size;
}

void copy(char *dest, const char *src) {
    while ((*dest++ = *src++)) {}
}

bool equal(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

long path_call(unsigned number, const char *path, void *value) {
    return call(number, (uintptr_t)path, length(path), (uintptr_t)value);
}

long change(unsigned number, const char *path, const char *value) {
    struct sonia_value data = {value, length(value)};
    return path_call(number, path, &data);
}

const char *error_text(long code) {
    switch (code) {
    case SONIA_MISSING: return "Not found";
    case SONIA_DENIED: return "Read only";
    case SONIA_EXISTS: return "Exists";
    case SONIA_BUSY: return "Busy";
    case SONIA_FULL: return "No space";
    case SONIA_MEMORY: return "Out of memory";
    case SONIA_IO: return "Disk error";
    case SONIA_IS_DIR: return "Is a directory";
    case SONIA_NOT_DIR: return "Not a directory";
    default: return "Invalid path";
    }
}

// Retain the last cells to avoid a privilege transition for every unchanged glyph.
unsigned width, height;
static uint16_t *screen;

// The screen cache stays at the heap base while application storage grows.
void *workspace(size_t bytes) {
    size_t prefix = (size_t)width * height * sizeof *screen;
    prefix = (prefix + 15) & ~(size_t)15;
    if (bytes > SIZE_MAX - prefix) return NULL;
    long base = call(SONIA_HEAP, prefix + bytes, 0, 0);
    return base < 0 ? NULL : (void *)((uintptr_t)base + prefix);
}

void highlight(unsigned row, unsigned x, size_t count) {
    while (x < width && count--) {
        screen[row * width + x] |= 256;
        call(SONIA_CELL, x, row, screen[row * width + x]);
        ++x;
    }
}

void reset(void) {
    unsigned columns = call(SONIA_COLUMNS, 0, 0, 0);
    unsigned rows = call(SONIA_ROWS, 0, 0, 0);
    if (!screen || columns != width || rows != height) {
        width = columns;
        height = rows;
        long base = call(SONIA_HEAP, (size_t)width * height * sizeof *screen, 0, 0);
        if (base < 0) call(SONIA_EXIT, 1, 0, 0);
        screen = (void *)base;
    }
    call(SONIA_CLEAR, 0, 0, 0);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) screen[y * width + x] = ' ';
}

int key(void) { return call(SONIA_KEY, 0, 0, 0); }
int shift_key(void) { return call(SONIA_KEY, SONIA_KEY_SHIFT_TAP, 0, 0); }
void cursor(unsigned x, unsigned y) { call(SONIA_POSITION, x, y, 0); }

void line(unsigned row, const char *prefix, const char *text, size_t size, bool inverse) {
    for (unsigned x = 0; x < width; ++x) {
        int ch = ' ';
        if (*prefix) ch = *prefix++;
        else if (size) { ch = *text++; --size; }
        if (ch < 32 || ch > 126) ch = '?';
        if (inverse) ch |= 256;
        if (screen[row * width + x] == ch) continue;
        call(SONIA_CELL, x, row, ch);
        screen[row * width + x] = ch;
    }
}

void status(const char *message) {
    line(height - 1, "", message, length(message), false);
}

bool confirm(const char *question) {
    status(question);
    cursor(length(question) + 1, height - 1);
    int c = key();
    return c == 'y' || c == 'Y';
}

bool prompt(const char *label, char *value, size_t capacity) {
    size_t n = length(value), pos = n, offset = 0;
    unsigned start = length(label);
    for (;;) {
        if (pos < offset) offset = pos;
        if (pos - offset >= width - start) offset = pos - (width - start) + 1;
        line(height - 1, label, value + offset, n - offset, false);
        cursor(start + pos - offset, height - 1);
        int c = key();
        if (c == 27 || c == OVERFLOW) return false;
        if (c == '\n') return n != 0;
        if (c == HOME) pos = 0;
        else if (c == END) pos = n;
        else if (c == LEFT && pos) --pos;
        else if (c == RIGHT && pos < n) ++pos;
        else if ((c == '\b' && pos) || (c == DELETE_KEY && pos < n)) {
            if (c == '\b') --pos;
            for (size_t i = pos; i < n; ++i) value[i] = value[i + 1];
            --n;
        } else if (c >= 32 && c < 127) {
            if (n + 1 >= capacity) {
                status("Input too long");
                while ((c = key()) != 27 && c != '\n') {}
                return false;
            }
            for (size_t i = n + 1; i > pos; --i) value[i] = value[i - 1];
            value[pos++] = c;
            ++n;
        }
    }
}
