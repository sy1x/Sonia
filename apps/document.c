#include "document.h"
#include "ui.h"

static char document[LIMIT], path[LIMIT], input[LIMIT], staging[LIMIT];
static size_t size, pos, top, left, goal;
static bool dirty, exists;
static const char *message;

static size_t start(size_t p) {
    while (p && document[p - 1] != '\n') --p;
    return p;
}

static size_t end(size_t p) {
    while (p < size && document[p] != '\n') ++p;
    return p;
}

static char *decimal(char *out, size_t value) {
    if (value >= 10) out = decimal(out, value / 10);
    *out++ = '0' + value % 10;
    return out;
}

static void render(const char *title, bool show_location) {
    size_t current = start(pos), column = pos - current;
    if (top > current) top = current;
    size_t row = 0;
    for (size_t i = top; i < current; ++i)
        if (document[i] == '\n') ++row;
    while (row >= (height - 2)) {
        top = end(top) + 1;
        --row;
    }
    if (column < left) left = column;
    if (column - left >= WIDTH) left = column - WIDTH + 1;
    char header[16];
    copy(header, title);
    copy(header + length(title), dirty ? " *  " : "    ");
    size_t room = WIDTH - length(header);
    size_t skip = length(path) > room ? length(path) - room : 0;
    line(0, header, path + skip, length(path + skip), true);
    size_t p = top;
    for (unsigned i = 1; i <= (height - 2); ++i) {
        size_t stop = end(p);
        size_t visible = stop - p > left ? stop - p - left : 0;
        line(i, "", document + stop - visible, visible, false);
        p = stop < size ? stop + 1 : stop;
    }
    if (message) status(message);
    else if (show_location) {
        size_t number = 1;
        for (size_t i = 0; i < current; ++i)
            if (document[i] == '\n') ++number;
        char info[WIDTH + 1] = "Ln ";
        char *next = decimal(info + 3, number);
        copy(next, "  Col ");
        next = decimal(next + 6, column + 1);
        copy(next, "    ^O Open   ^N New   ^S Save   ^D Delete   Esc Close");
        status(info);
    } else status("^O Open   ^N New   ^S Save   ^D Delete   Esc Close");
    cursor(column - left, row + 1);
    message = NULL;
}

static void replace_document(const char *name, size_t bytes, bool found) {
    copy(path, name);
    size = bytes;
    for (size_t i = 0; i < bytes; ++i) document[i] = staging[i];
    document[size] = 0;
    pos = top = left = goal = 0;
    dirty = false;
    exists = found;
}

static void load(const char *name) {
    long fd = call(SONIA_OPEN, (uintptr_t)name, length(name), SONIA_READ_ONLY);
    if (fd == SONIA_MISSING) {
        replace_document(name, 0, false);
        message = "New file";
        return;
    }
    if (fd < 0) { message = error_text(fd); return; }
    long count = call(SONIA_READ, fd, (uintptr_t)staging, sizeof staging);
    call(SONIA_CLOSE, fd, 0, 0);
    if (count < 0) { message = error_text(count); return; }
    if (count >= LIMIT) { message = "File too large"; return; }
    for (long i = 0; i < count; ++i) {
        int ch = staging[i];
        if (ch != '\n' && (ch < 32 || ch > 126)) {
            message = "Unsupported text";
            return;
        }
    }
    replace_document(name, count, true);
}

static void save(void) {
    copy(input, path);
    if (!*input && !prompt("Save  ", input, LIMIT)) return;
    if (!exists && path_call(SONIA_PATH, input, staging) >= 0 &&
        !confirm("Replace?  Y/N")) return;
    long result = change(SONIA_SAVE, input, document);
    if (result < 0) { message = error_text(result); return; }
    copy(path, input);
    dirty = false;
    exists = true;
    message = "Saved";
}

static void vertical(int direction) {
    size_t p = start(pos);
    if (direction < 0) {
        if (!p) return;
        p = start(p - 1);
    } else {
        p = end(pos);
        if (p == size) return;
        ++p;
    }
    size_t stop = end(p);
    pos = p + goal < stop ? p + goal : stop;
}

static void edit(int c) {
    if (c == UP || c == DOWN) { vertical(c == UP ? -1 : 1); return; }
    if (c == HOME) pos = start(pos);
    else if (c == END) pos = end(pos);
    else if (c == LEFT && pos) --pos;
    else if (c == RIGHT && pos < size) ++pos;
    else if ((c == '\b' && pos) || (c == DELETE_KEY && pos < size)) {
        if (c == '\b') --pos;
        for (size_t i = pos; i < size; ++i) document[i] = document[i + 1];
        --size;
        dirty = true;
    } else if (c == '\n' || c == '\t' || (c >= 32 && c < 127)) {
        size_t count = c == '\t' ? 4 - (pos - start(pos)) % 4 : 1;
        if (size + count >= LIMIT) { message = "File full"; return; }
        for (size_t i = size + 1; i > pos; --i) document[i - 1 + count] = document[i - 1];
        size += count;
        while (count--) document[pos++] = c == '\t' ? ' ' : c;
        dirty = true;
    } else if (c == OVERFLOW) message = "Input overflow";
    goal = pos - start(pos);
}

int edit_document(const char *title, bool show_location) {
    reset();
    if (call(SONIA_ARGUMENT, (uintptr_t)input, LIMIT, 0) > 0) load(input);
    for (;;) {
        render(title, show_location);
        int c = key();
        if (c == 27 || c == CTRL('n') || c == CTRL('o')) {
            if (dirty && !confirm("Discard changes?  Y/N")) continue;
            if (c == 27) break;
            if (c == CTRL('n')) replace_document("", 0, false);
            else {
                input[0] = 0;
                if (prompt("Open  ", input, LIMIT)) load(input);
            }
        } else if (c == CTRL('s')) save();
        else if (c == CTRL('d')) {
            if (!exists || !confirm("Delete file?  Y/N")) continue;
            long result = path_call(SONIA_REMOVE, path, NULL);
            if (result < 0) message = error_text(result);
            else replace_document("", 0, false);
        } else edit(c);
    }
    reset();
    return 0;
}
