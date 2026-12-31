#include "console.h"
#include "heap.h"
#include "machine.h"
#include "video.h"
#include <font8x8_basic.h>

struct glyph {
    uint32_t ch;
    bool inverse;
};

static struct glyph *grid;
static struct display fb;
static unsigned boot_width, boot_height;
static size_t origin;
static unsigned requested, side, columns, rows, col, row;

static void paint(unsigned x, unsigned y) {
    struct glyph g = grid[y * columns + x];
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
    if (x >= columns || y >= rows) return;
    if (grid[y * columns + x].ch == ch && grid[y * columns + x].inverse == inverse) return;
    grid[y * columns + x] = (struct glyph){ch, inverse};
    paint(x, y);
}

void position(unsigned x, unsigned y) {
    if (x >= columns || y >= rows || (col == x && row == y)) return;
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
unsigned console_columns(void) { return columns; }
unsigned console_text_size(void) { return side; }
unsigned console_requested_size(void) { return requested; }
unsigned console_rows(void) { return rows; }

void clear(void) {
    col = row = 0;
    for (size_t y = 0; y < fb.height; ++y)
        for (size_t x = 0; x < fb.width; ++x) fb.pixels[y * fb.stride + x] = 0;
    for (unsigned y = 0; y < rows; ++y)
        for (unsigned x = 0; x < columns; ++x) grid[y * columns + x] = (struct glyph){' ', false};
    paint(0, 0);
}

static size_t limit(struct display screen, unsigned min_columns) {
    size_t size = screen.width / min_columns;
    if (size > screen.height / MIN_ROWS) size = screen.height / MIN_ROWS;
    return size;
}

unsigned console_text_limit(void) { return limit(fb, MIN_COLS); }

static bool configure(struct display screen, bool change_mode, unsigned pixels) {
    size_t size = limit(screen, pixels ? MIN_COLS : DEFAULT_COLS);
    if (pixels && pixels < size) size = pixels;
    if (size < 8) return false;
    size_t width = pixels ? screen.width / size : DEFAULT_COLS;
    size_t count = screen.height / size;
    if (count > SIZE_MAX / sizeof *grid / width) return false;
    struct glyph *next = kmalloc(count * width * sizeof *grid);
    if (!next) return false;
    if (change_mode && !video_mode(screen.width, screen.height)) {
        kfree(next);
        // A failed mode readback may have blanked the original framebuffer.
        for (unsigned y = 0; y < rows; ++y)
            for (unsigned x = 0; x < columns; ++x) paint(x, y);
        return false;
    }
    kfree(grid);
    grid = next;
    requested = pixels;
    columns = width;
    side = size;
    rows = count;
    fb = screen;
    origin = (fb.height - rows * side) / 2 * fb.stride + (fb.width - columns * side) / 2;
    clear();
    return true;
}

bool console_set_text_size(unsigned pixels) {
    if (pixels && (pixels < 8 || pixels > UINT16_MAX / MIN_COLS)) return false;
    return pixels == requested || configure(fb, false, pixels);
}

void console_init(struct display screen) {
    boot_width = screen.width;
    boot_height = screen.height;
    if (!configure(screen, false, 0)) panic("terminal allocation");
}

bool console_default(void) {
    return console_resize(boot_width, boot_height);
}

bool console_resize(unsigned width, unsigned height) {
    if (width < 640 || height < 400 || width > UINT16_MAX || height > UINT16_MAX || width % 8)
        return false;
    if (width == fb.width && height == fb.height) return true;
    return configure((struct display){fb.pixels, width, height, width, fb.white}, true, requested);
}

static void newline(void) {
    if (row + 1 < rows) {
        position(0, row + 1);
        return;
    }
    position(0, row);
    for (unsigned y = 0; y < rows; ++y) {
        for (unsigned x = 0; x < columns; ++x) {
            struct glyph g = y + 1 < rows ? grid[(y + 1) * columns + x] : (struct glyph){' ', false};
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
            if (col + 1 == columns) newline();
            else position(col + 1, row);
        }
    }
}
