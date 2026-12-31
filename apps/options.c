#include "ui.h"

struct mode { unsigned w, h; };
static const struct mode modes[] = {
    {640, 400}, {640, 480}, {800, 600}, {1024, 768}, {1152, 864},
    {1280, 720}, {1280, 800}, {1280, 960}, {1280, 1024}, {1360, 768},
    {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050}, {1920, 1080},
    {1920, 1200}, {2560, 1440}
};

static char *decimal(char *out, unsigned n) {
    if (n >= 10) out = decimal(out, n / 10);
    *out++ = '0' + n % 10;
    *out = 0;
    return out;
}

static void field(unsigned row, const char *label, const char *value, bool selected) {
    char text[] = "  <                >  ";
    size_t n = length(value);
    size_t start = (sizeof text - 1 - n) / 2;
    for (size_t i = 0; i < n; ++i) text[start + i] = value[i];
    line(row, label, text, sizeof text - 1, false);
    if (selected) {
        highlight(row, 16, sizeof text - 1);
        cursor(37, row);
    }
}

static void draw(const struct sonia_display *d, bool text) {
    char value[24];
    char *p = decimal(value, d->width);
    *p++ = 'x';
    decimal(p, d->height);
    field(2, "  Resolution    ", value, !text);
    p = value;
    if (!d->requested) {
        copy(p, "Auto (");
        p += 6;
    }
    copy(decimal(p, d->size), d->requested ? " px" : " px)");
    field(3, "  Text size     ", value, text);
}

// Find the adjacent preset even if the shell chose a custom mode.
static long change_mode(const struct sonia_display *d, bool forward) {
    size_t count = sizeof modes / sizeof *modes;
    for (size_t i = 0; i < count; ++i) {
        struct mode m = modes[forward ? i : count - 1 - i];
        if (m.w == d->width && m.h == d->height) continue;
        if ((m.w > d->width || (m.w == d->width && m.h > d->height)) == forward)
            return call(SONIA_DISPLAY, SONIA_DISPLAY_MODE, m.w, m.h);
    }
    return 0;
}

int main(void) {
    bool text = false;
    long result = 0;
    for (;;) {
        struct sonia_display d;
        if (call(SONIA_DISPLAY, SONIA_DISPLAY_GET, (uintptr_t)&d, 0)) return 1;
        reset();
        line(0, "Options", "", 0, true);
        if (result == SONIA_INVALID) status("Unsupported resolution");
        else if (result < 0) status("Not saved");
        for (;;) {
            draw(&d, text);
            int k = key();
            if (k == 27) {
                call(SONIA_CLEAR, 0, 0, 0);
                return 0;
            }
            if (k == UP) text = false;
            else if (k == DOWN) text = true;
            else if (k == '\t' || k == BACK_TAB) text = !text;
            else if (k == LEFT || k == RIGHT || k == '\n' || (text && k == HOME)) {
                if (!text) result = change_mode(&d, k != LEFT);
                else {
                    unsigned size = d.size;
                    if (k == HOME || k == '\n' || (k == LEFT && size == 8)) size = 0;
                    else if (k == LEFT) --size;
                    else if (size < d.limit) ++size;
                    else continue;
                    result = call(SONIA_DISPLAY, SONIA_DISPLAY_TEXT, size, 0);
                }
                break;
            }
        }
    }
}
