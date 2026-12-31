#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

enum { DEFAULT_COLS = 80, MIN_COLS = 40, MIN_ROWS = 25 };
enum { LEFT = 256, RIGHT, UP, DOWN, HOME, END, DELETE_KEY, BACK_TAB, INPUT_OVERFLOW };

struct display {
    uint32_t *pixels;
    size_t width, height, stride;
    uint32_t white;
};

void console_init(struct display screen);
bool console_default(void);
bool console_resize(unsigned width, unsigned height);
unsigned console_width(void);
unsigned console_height(void);
unsigned console_columns(void);
unsigned console_text_size(void);
unsigned console_text_limit(void);
unsigned console_requested_size(void);
bool console_set_text_size(unsigned pixels);
unsigned console_rows(void);
void clear(void);
void position(unsigned x, unsigned y);
void cell(unsigned x, unsigned y, uint32_t character, bool inverse);
void output(const char *text);
unsigned cursor_column(void);
unsigned cursor_row(void);
_Noreturn void shell(void);
