#include "console.h"
#include "settings.h"

// A failed save leaves the live display usable until the next boot.
enum result set_resolution(unsigned width, unsigned height) {
    if (!console_resize(width, height)) return INVALID;
    struct preferences saved = fs_preferences();
    saved.width = width;
    saved.height = height;
    return fs_set_preferences(saved);
}

enum result set_text_size(unsigned pixels) {
    if (pixels && (pixels < 8 || pixels > console_text_limit())) return INVALID;
    if (!console_set_text_size(pixels)) return NO_SPACE;
    struct preferences saved = fs_preferences();
    if (saved.text_size == pixels) return OK;
    saved.text_size = pixels;
    return fs_set_preferences(saved);
}
