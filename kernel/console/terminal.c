#include "console.h"
#include "heap.h"
#include "machine.h"
#include "video.h"
#include <font8x8_basic.h>

struct glyph {
    uint32_t ch;
    bool inverse;
};

static struct glyph (*grid)[COLS];
static struct display fb;
static unsigned boot_width, boot_height;
static size_t origin;
static unsigned side, rows, col, row;

static void paint(unsigned x, unsigned y) {
    struct glyph g = grid[y][x];
    unsigned ch = g.ch < 128 ? g.ch : '?';
    size_t offset = origin + (y * fb.stride + x) * side;
    for (unsigned v = 0; v < side; ++v) {
        unsigned source = v * 8 / side;
        // Raise the lowercase x-height without moving the baseline or descenders.
        if (ch >= 'a' && ch <= 'z' && (source == 1 || source == 2))
            source = (v + side / 16) * 8 / side;
        uint8_t bits = font8x8_basic[ch][source];
        if (x == col && y == row && source == 7) bits ^= 255;
        for (unsigned u = 0; u < side; ++u) {
            bool ink = bits & (1u << (u * 8 / side));
            fb.pixels[offset + u] = ink != g.inverse ? fb.white : 0;
        }
        offset += fb.stride;
    }
}

void cell(unsigned x, unsigned y, uint32_t ch, bool inverse) {
    if (x >= COLS || y >= rows) return;
    if (grid[y][x].ch == ch && grid[y][x].inverse == inverse) return;
    grid[y][x] = (struct glyph){ch, inverse};
    paint(x, y);
}

void position(unsigned x, unsigned y) {
    if (x >= COLS || y >= rows || (col == x && row == y)) return;
    unsigned old_x = col, old_y = row;
    col = x;
    row = y;
    paint(old_x, old_y);
    paint(col, row);
}

unsigned cursor_column(void) { return col; }
unsigned cursor_row(void) { return row; }
unsigned console_width(void) { return fb.width; }
unsigned console_height(void) { return fb.height; }
unsigned console_rows(void) { return rows; }

void clear(void) {
    col = row = 0;
    for (size_t y = 0; y < fb.height; ++y)
        for (size_t x = 0; x < fb.width; ++x) fb.pixels[y * fb.stride + x] = 0;
    for (unsigned y = 0; y < rows; ++y)
        for (unsigned x = 0; x < COLS; ++x) grid[y][x] = (struct glyph){' ', false};
    paint(0, 0);
}

static bool configure(struct display screen, bool change_mode) {
    size_t size = screen.width / COLS;
    if (size > screen.height / MIN_ROWS) size = screen.height / MIN_ROWS;
    if (size < 8) return false;
    size_t count = screen.height / size;
    if (count > SIZE_MAX / sizeof *grid) return false;
    struct glyph (*next)[COLS] = kmalloc(count * sizeof *grid);
    if (!next) return false;
    if (change_mode && !video_mode(screen.width, screen.height)) {
        kfree(next);
        // A failed mode readback may have blanked the original framebuffer.
        for (unsigned y = 0; y < rows; ++y)
            for (unsigned x = 0; x < COLS; ++x) paint(x, y);
        return false;
    }
    kfree(grid);
    grid = next;
    side = size;
    rows = count;
    fb = screen;
    origin = (fb.height - rows * side) / 2 * fb.stride + (fb.width - COLS * side) / 2;
    clear();
    return true;
}

void console_init(struct display screen) {
    boot_width = screen.width;
    boot_height = screen.height;
    if (!configure(screen, false)) panic("terminal allocation");
}

bool console_default(void) {
    return console_resize(boot_width, boot_height);
}

bool console_resize(unsigned width, unsigned height) {
    if (width < 640 || height < 400 || width > UINT16_MAX || height > UINT16_MAX || width % 8)
        return false;
    if (width == fb.width && height == fb.height) return true;
    return configure((struct display){fb.pixels, width, height, width, fb.white}, true);
}

static void newline(void) {
    if (row + 1 < rows) {
        position(0, row + 1);
        return;
    }
    position(0, row);
    for (unsigned y = 0; y < rows; ++y) {
        for (unsigned x = 0; x < COLS; ++x) {
            struct glyph g = y + 1 < rows ? grid[y + 1][x] : (struct glyph){' ', false};
            cell(x, y, g.ch, g.inverse);
        }
    }
}

void output(const char *text) {
    log_text(text);
    while (*text) {
        char ch = *text++;
        if (ch == '\n') newline();
        else {
            cell(col, row, ch, false);
            if (col + 1 == COLS) newline();
            else position(col + 1, row);
        }
    }
}
