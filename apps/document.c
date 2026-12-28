#include "document.h"
#include "ui.h"

static char document[SONIA_TEXT_MAX + 1], staging[SONIA_TEXT_MAX + 1];
static char path[LIMIT], input[LIMIT], query[LIMIT];
static size_t match;

struct step {
    uint16_t at, before;
    char ch;
    int8_t count; // Insert one character or tab padding, or delete one character.
};
static struct step *history;
static size_t capacity, used, total, saved;
static const char shortcuts[] = "^O Open ^N New ^S Save ^D Del ^Z Undo ^Y Redo ^F Find ^G Next Esc Close";
static size_t size, pos, top, left, goal;
static bool exists;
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
    if (match >= WIDTH) left = column;
    else if (match && column - left + match > WIDTH)
        left = column + match - WIDTH;
    char header[16];
    copy(header, title);
    copy(header + length(title), used != saved ? " *  " : "    ");
    size_t room = WIDTH - length(header);
    size_t skip = length(path) > room ? length(path) - room : 0;
    line(0, header, path + skip, length(path + skip), true);
    size_t p = top;
    for (unsigned i = 1; i <= (height - 2); ++i) {
        size_t stop = end(p);
        size_t visible = stop - p > left ? stop - p - left : 0;
        line(i, "", document + stop - visible, visible, false);
        if (match && i == row + 1) highlight(i, column - left, match);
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
        copy(next, "  ^Z Undo ^Y Redo ^F Find ^G Next ^S Save Esc Close");
        status(info);
    } else status(shortcuts);
    cursor(column - left, row + 1);
    message = NULL;
}

static void replace_document(const char *name, size_t bytes, bool found) {
    copy(path, name);
    size = bytes;
    for (size_t i = 0; i < bytes; ++i) document[i] = staging[i];
    document[size] = 0;
    pos = top = left = goal = 0;
    used = total = capacity = saved = 0;
    history = NULL;
    workspace(0);
    query[0] = 0;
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
    size_t count = 0;
    long n = 0;
    while (count < sizeof staging) {
        size_t chunk = sizeof staging - count;
        if (chunk > 4096) chunk = 4096;
        n = call(SONIA_READ, fd, (uintptr_t)(staging + count), chunk);
        if (n <= 0) break;
        count += n;
    }
    call(SONIA_CLOSE, fd, 0, 0);
    if (n < 0) { message = error_text(n); return; }
    if (count == sizeof staging) { message = "File too large"; return; }
    for (size_t i = 0; i < count; ++i) {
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
    saved = used;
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

static void apply(struct step step, bool forward) {
    int count = forward ? step.count : -step.count;
    size_t at = step.at;
    if (count > 0) {
        for (size_t i = size + 1; i > at; --i) document[i - 1 + count] = document[i - 1];
        size += count;
        while (count--) document[at++] = step.ch;
    } else {
        size_t n = -count;
        for (size_t i = at; i + n <= size; ++i) document[i] = document[i + n];
        size -= n;
    }
    pos = forward ? at : step.before;
    top = start(top > size ? size : top);
}

static void record(size_t at, char ch, int count) {
    if (used == capacity) {
        struct step *more = workspace((capacity + 512) * sizeof *history);
        if (!more) { message = "Out of memory"; return; }
        history = more;
        capacity += 512;
    }
    // A new branch can make the saved version unreachable via redo.
    if (saved > used) saved = SIZE_MAX;
    history[used++] = (struct step){at, pos, ch, count};
    total = used;
    apply(history[used - 1], true);
}

static void find(bool repeat) {
    static uint16_t prefix[LIMIT];
    if (!repeat || !query[0]) {
        input[0] = 0;
        if (!prompt("Find  ", input, LIMIT)) return;
        copy(query, input);
        repeat = false;
    }
    size_t n = length(query);
    for (size_t i = 1, j = 0; i < n; ++i) {
        while (j && query[i] != query[j]) j = prefix[j - 1];
        if (query[i] == query[j]) ++j;
        prefix[i] = j;
    }
    // Keep the first hit for wraparound, including overlapping matches.
    size_t hit = SIZE_MAX;
    for (size_t i = 0, j = 0; i < size; ++i) {
        while (j && document[i] != query[j]) j = prefix[j - 1];
        if (document[i] == query[j]) ++j;
        if (j == n) {
            size_t at = i + 1 - n;
            if (at >= pos + repeat) { hit = at; break; }
            if (hit == SIZE_MAX) hit = at;
            j = prefix[j - 1];
        }
    }
    if (hit == SIZE_MAX) { message = "Not found"; return; }
    pos = hit;
    goal = pos - start(pos);
    match = n;
}

static void edit(int c) {
    if (c == UP || c == DOWN) { vertical(c == UP ? -1 : 1); return; }
    if (c == HOME) pos = start(pos);
    else if (c == END) pos = end(pos);
    else if (c == LEFT && pos) --pos;
    else if (c == RIGHT && pos < size) ++pos;
    else if (c == CTRL('z')) {
        if (used) apply(history[--used], false);
    } else if (c == CTRL('y')) {
        if (used < total) apply(history[used++], true);
    } else if ((c == '\b' && pos) || (c == DELETE_KEY && pos < size)) {
        size_t at = pos - (c == '\b');
        record(at, document[at], -1);
    } else if (c == '\n' || c == '\t' || (c >= 32 && c < 127)) {
        size_t count = c == '\t' ? 4 - (pos - start(pos)) % 4 : 1;
        if (size + count > SONIA_TEXT_MAX) { message = "File full"; return; }
        record(pos, c == '\t' ? ' ' : c, count);
    } else if (c == OVERFLOW) message = "Input overflow";
    goal = pos - start(pos);
}

int edit_document(const char *title, bool show_location) {
    reset();
    if (call(SONIA_ARGUMENT, (uintptr_t)input, LIMIT, 0) > 0) load(input);
    for (;;) {
        render(title, show_location);
        int c = key();
        match = 0;
        if (c == CTRL('f') || c == CTRL('g')) find(c == CTRL('g'));
        else if (c == 27 || c == CTRL('n') || c == CTRL('o')) {
            if (used != saved && !confirm("Discard changes?  Y/N")) continue;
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
