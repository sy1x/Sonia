#include "document.h"
#include "ui.h"

static struct document plain;
static char staging[SONIA_TEXT_MAX + 1];
static char path[LIMIT], input[LIMIT];
static struct document *histories;
static struct step *steps;
static size_t history_size;

struct step {
    uint16_t at, before;
    char ch;
    int8_t count; // Insert one character or tab padding, or delete one character.
};
static const char shortcuts[] = "^O Open ^N New ^S Save ^D Del ^Z Undo ^Y Redo ^F Find ^G Next Esc Close";
static bool exists;
static const char *message;

static size_t start(struct document *doc, size_t p) {
    while (p && doc->text[p - 1] != '\n') --p;
    return p;
}

static size_t end(struct document *doc, size_t p) {
    while (p < doc->size && doc->text[p] != '\n') ++p;
    return p;
}

static char *decimal(char *out, size_t value) {
    if (value >= 10) out = decimal(out, value / 10);
    *out++ = '0' + value % 10;
    return out;
}

void document_draw(struct document *doc, const char *title, const char *name,
                   const char *tab, bool dirty, const char *help) {
    size_t current = start(doc, doc->pos), column = doc->pos - current;
    if (doc->top > current) doc->top = current;
    size_t row = 0;
    for (size_t i = doc->top; i < current; ++i)
        if (doc->text[i] == '\n') ++row;
    while (row >= (height - 2)) {
        doc->top = end(doc, doc->top) + 1;
        --row;
    }
    if (column < doc->left) doc->left = column;
    if (column - doc->left >= width) doc->left = column - width + 1;
    if (doc->match >= width) doc->left = column;
    else if (doc->match && column - doc->left + doc->match > width)
        doc->left = column + doc->match - width;
    char header[24];
    copy(header, title);
    copy(header + length(title), dirty ? " *  " : "    ");
    size_t room = width - length(header) - (tab ? length(tab) + 4 : 0);
    size_t skip = length(name) > room ? length(name) - room : 0;
    static char heading[LIMIT + 64];
    copy(heading, header);
    copy(heading + length(header), name + skip);
    if (tab) {
        size_t at = length(heading);
        heading[at++] = ' ';
        heading[at++] = ' ';
        heading[at++] = '[';
        copy(heading + at, tab);
        at += length(tab);
        heading[at++] = ']';
        heading[at] = 0;
    }
    line(0, "", heading, length(heading), true);
    size_t p = doc->top;
    for (unsigned i = 1; i <= (height - 2); ++i) {
        size_t stop = end(doc, p);
        size_t visible = stop - p > doc->left ? stop - p - doc->left : 0;
        line(i, "", doc->text + stop - visible, visible, false);
        if (doc->match && i == row + 1) highlight(i, column - doc->left, doc->match);
        p = stop < doc->size ? stop + 1 : stop;
    }
    if (message) status(message);
    else if (help) {
        size_t number = 1;
        for (size_t i = 0; i < current; ++i)
            if (doc->text[i] == '\n') ++number;
        char info[96] = "Ln ";
        char *next = decimal(info + 3, number);
        copy(next, "  Col ");
        next = decimal(next + 6, column + 1);
        copy(next, help);
        status(info);
    } else status(width < sizeof shortcuts - 1 ? "^O Open ^S Save ^F Find Esc Close" : shortcuts);
    cursor(column - doc->left, row + 1);
    message = NULL;
}

void document_message(const char *text) { message = text; }

void document_reset(struct document *doc, const char *source, size_t bytes) {
    if (doc->capacity) {
        size_t end = doc->offset + doc->capacity;
        for (size_t i = end; i < history_size; ++i) steps[i - doc->capacity] = steps[i];
        struct document **link = &histories;
        while (*link != doc) link = &(*link)->next;
        *link = doc->next;
        for (struct document *other = doc->next; other; other = other->next)
            other->offset -= doc->capacity;
        history_size -= doc->capacity;
        workspace(history_size * sizeof *steps);
    }
    doc->size = bytes;
    for (size_t i = 0; i < bytes; ++i) doc->text[i] = source[i];
    doc->text[bytes] = 0;
    doc->pos = doc->top = doc->left = doc->goal = doc->match = 0;
    doc->used = doc->total = doc->capacity = doc->saved = doc->offset = 0;
    doc->query[0] = 0;
    doc->next = NULL;
}

static bool replace_document(const struct document_mode *mode, const char *name,
                             size_t bytes, bool found) {
    if (mode) {
        if (!mode->open(staging, bytes)) { message = "Invalid Sonia project"; return false; }
    } else document_reset(&plain, staging, bytes);
    copy(path, name);
    exists = found;
    return true;
}

static bool load(const struct document_mode *mode, const char *name) {
    long fd = call(SONIA_OPEN, (uintptr_t)name, length(name), SONIA_READ_ONLY);
    if (fd == SONIA_MISSING) {
        if (replace_document(mode, name, 0, false)) message = "New file";
        return false;
    }
    if (fd < 0) { message = error_text(fd); return false; }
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
    if (n < 0) { message = error_text(n); return false; }
    if (count == sizeof staging) { message = "File too large"; return false; }
    for (size_t i = 0; i < count; ++i) {
        int ch = staging[i];
        if (ch != '\n' && (ch < 32 || ch > 126)) {
            message = "Unsupported text";
            return false;
        }
    }
    staging[count] = 0;
    return replace_document(mode, name, count, true);
}

static bool hx_name(const char *name) {
    size_t n = length(name);
    return n >= 3 && equal(name + n - 3, ".hx");
}

static void save(const struct document_mode *mode) {
    copy(input, path);
    if (!*input && !prompt("Save  ", input, LIMIT)) return;
    bool same_file = exists;
    if (mode && !hx_name(input)) {
        size_t n = length(input);
        if (n + 3 >= LIMIT) { message = "Path too long"; return; }
        copy(input + n, ".hx");
        same_file = false;
    }
    if (!same_file && path_call(SONIA_PATH, input, staging) >= 0 &&
        !confirm("Replace?  Y/N")) return;
    const char *source = mode ? mode->pack(staging) : plain.text;
    if (!source) { message = "Project too large to save"; return; }
    long result = change(SONIA_SAVE, input, source);
    if (result < 0) { message = error_text(result); return; }
    copy(path, input);
    if (mode) mode->mark_saved();
    else plain.saved = plain.used;
    exists = true;
    message = "Saved";
}

static void vertical(struct document *doc, int direction) {
    size_t p = start(doc, doc->pos);
    if (direction < 0) {
        if (!p) return;
        p = start(doc, p - 1);
    } else {
        p = end(doc, doc->pos);
        if (p == doc->size) return;
        ++p;
    }
    size_t stop = end(doc, p);
    doc->pos = p + doc->goal < stop ? p + doc->goal : stop;
}

static void apply(struct document *doc, struct step step, bool forward) {
    int count = forward ? step.count : -step.count;
    size_t at = step.at;
    if (count > 0) {
        for (size_t i = doc->size + 1; i > at; --i) doc->text[i - 1 + count] = doc->text[i - 1];
        doc->size += count;
        while (count--) doc->text[at++] = step.ch;
    } else {
        size_t n = -count;
        for (size_t i = at; i + n <= doc->size; ++i) doc->text[i] = doc->text[i + n];
        doc->size -= n;
    }
    doc->pos = forward ? at : step.before;
    doc->top = start(doc, doc->top > doc->size ? doc->size : doc->top);
}

static struct step *history(struct document *doc) {
    return steps + doc->offset;
}

static void record(struct document *doc, size_t at, char ch, int count) {
    enum { GROW = 512 };
    if (doc->used == doc->capacity) {
        struct step *more = workspace((history_size + GROW) * sizeof *steps);
        if (!more) { message = "Out of memory"; return; }
        steps = more;
        if (!doc->capacity) {
            struct document **link = &histories;
            while (*link) link = &(*link)->next;
            *link = doc;
            doc->offset = history_size;
        }
        size_t end = doc->offset + doc->capacity;
        for (size_t i = history_size; i > end; --i) steps[i - 1 + GROW] = steps[i - 1];
        for (struct document *other = doc->next; other; other = other->next)
            other->offset += GROW;
        doc->capacity += GROW;
        history_size += GROW;
    }
    // A new branch can make the saved version unreachable via redo.
    if (doc->saved > doc->used) doc->saved = SIZE_MAX;
    struct step step = {at, doc->pos, ch, count};
    history(doc)[doc->used++] = step;
    doc->total = doc->used;
    apply(doc, step, true);
}

static void find(struct document *doc, bool repeat) {
    static uint16_t prefix[LIMIT];
    if (!repeat || !doc->query[0]) {
        input[0] = 0;
        if (!prompt("Find  ", input, LIMIT)) return;
        copy(doc->query, input);
        repeat = false;
    }
    size_t n = length(doc->query);
    for (size_t i = 1, j = 0; i < n; ++i) {
        while (j && doc->query[i] != doc->query[j]) j = prefix[j - 1];
        if (doc->query[i] == doc->query[j]) ++j;
        prefix[i] = j;
    }
    // Keep the first hit for wraparound, including overlapping matches.
    size_t hit = SIZE_MAX;
    for (size_t i = 0, j = 0; i < doc->size; ++i) {
        while (j && doc->text[i] != doc->query[j]) j = prefix[j - 1];
        if (doc->text[i] == doc->query[j]) ++j;
        if (j == n) {
            size_t at = i + 1 - n;
            if (at >= doc->pos + repeat) { hit = at; break; }
            if (hit == SIZE_MAX) hit = at;
            j = prefix[j - 1];
        }
    }
    if (hit == SIZE_MAX) { message = "Not found"; return; }
    doc->pos = hit;
    doc->goal = doc->pos - start(doc, doc->pos);
    doc->match = n;
}

void document_key(struct document *doc, int c) {
    doc->match = 0;
    if (c == CTRL('f') || c == CTRL('g')) { find(doc, c == CTRL('g')); return; }
    if (c == UP || c == DOWN) { vertical(doc, c == UP ? -1 : 1); return; }
    if (c == HOME) doc->pos = start(doc, doc->pos);
    else if (c == END) doc->pos = end(doc, doc->pos);
    else if (c == LEFT && doc->pos) --doc->pos;
    else if (c == RIGHT && doc->pos < doc->size) ++doc->pos;
    else if (c == CTRL('z')) {
        if (doc->used) apply(doc, history(doc)[--doc->used], false);
    } else if (c == CTRL('y')) {
        if (doc->used < doc->total) apply(doc, history(doc)[doc->used++], true);
    } else if ((c == '\b' && doc->pos) || (c == DELETE_KEY && doc->pos < doc->size)) {
        size_t at = doc->pos - (c == '\b');
        record(doc, at, doc->text[at], -1);
    } else if (c == '\n' || c == '\t' || (c >= 32 && c < 127)) {
        size_t count = c == '\t' ? 4 - (doc->pos - start(doc, doc->pos)) % 4 : 1;
        if (doc->size + count > SONIA_TEXT_MAX) { message = "File full"; return; }
        record(doc, doc->pos, c == '\t' ? ' ' : c, count);
    } else if (c == OVERFLOW) message = "Input overflow";
    doc->goal = doc->pos - start(doc, doc->pos);
}

int edit_document(const char *title, const struct document_mode *mode) {
    reset();
    if (mode) mode->open("", 0);
    if (call(SONIA_ARGUMENT, (uintptr_t)input, LIMIT, 0) > 0) {
        if (mode && input[0] == '\n') {
            if (load(mode, input + 1)) mode->run();
            reset();
            return 0;
        }
        load(mode, input);
    }
    for (;;) {
        struct document *doc = mode ? mode->active() : &plain;
        bool dirty = mode ? mode->dirty() : doc->used != doc->saved;
        document_draw(doc, title, path, mode ? mode->tab_name() : NULL, dirty,
                      mode ? "  ^P Preview Tab Switch Shift Console ^S Save" : NULL);
        int c = mode ? shift_key() : key();
        doc->match = 0;
        if (mode && mode->handle_key(c)) continue;
        if (c == 27 || c == CTRL('n') || c == CTRL('o')) {
            if (dirty && !confirm("Discard changes?  Y/N")) continue;
            if (c == 27) break;
            if (c == CTRL('n')) replace_document(mode, "", 0, false);
            else {
                input[0] = 0;
                if (prompt("Open  ", input, LIMIT)) load(mode, input);
            }
        } else if (c == CTRL('s')) save(mode);
        else if (c == CTRL('d')) {
            if (!exists || !confirm("Delete file?  Y/N")) continue;
            long result = path_call(SONIA_REMOVE, path, NULL);
            if (result < 0) message = error_text(result);
            else replace_document(mode, "", 0, false);
        } else document_key(doc, c);
    }
    reset();
    return 0;
}
