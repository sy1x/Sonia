#pragma once
#include <sonia/abi.h>
#include <stddef.h>
#include <stdbool.h>

enum { LIMIT = SONIA_PATH_BYTES };
extern unsigned width, height;
enum { LEFT = 256, RIGHT, UP, DOWN, HOME, END, DELETE_KEY, BACK_TAB, OVERFLOW };
#define CTRL(letter) ((letter) - 'a' + 1)

static inline long call(long number, uintptr_t a, uintptr_t b, uintptr_t c) {
    long result;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c) : "memory", "cc");
    return result;
}

size_t length(const char *s);
void copy(char *dest, const char *src);
bool equal(const char *a, const char *b);
long path_call(unsigned number, const char *path, void *value);
long change(unsigned number, const char *path, const char *value);
const char *error_text(long code);

void reset(void);
void *workspace(size_t bytes);
void highlight(unsigned row, unsigned x, size_t count);
int key(void);
int shift_key(void);
void cursor(unsigned x, unsigned y);
void line(unsigned row, const char *prefix, const char *text, size_t size, bool inverse);
void status(const char *message);
bool prompt(const char *label, char *value, size_t capacity);
bool confirm(const char *question);
