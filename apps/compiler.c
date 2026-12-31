#include "document.h"

enum { TAB_LIMIT = 16, SHORTCUT_LIMIT = 16, NAME_BYTES = 25 };
static const char project_header[] = "#!sonia-project 1\n";

struct tab {
    char name[NAME_BYTES];
    struct document source;
};

struct shortcut {
    char name[NAME_BYTES];
    char source[SONIA_TEXT_MAX + 1];
    bool running;
};

struct parser {
    const char *at, *end;
};

static struct tab tabs[TAB_LIMIT];
static struct shortcut shortcuts[SHORTCUT_LIMIT];
static struct document draft;
static unsigned current, tab_count;
static bool project_changed;

static void spaces(struct parser *p) {
    while (p->at < p->end && *p->at == ' ') ++p->at;
}

static bool take(struct parser *p, const char *token) {
    const char *at = p->at;
    while (*token && at < p->end && *at == *token) { ++at; ++token; }
    if (*token) return false;
    p->at = at;
    return true;
}

static bool quoted(struct parser *p, char *out, size_t capacity) {
    spaces(p);
    if (!take(p, "\"")) return false;
    size_t size = 0;
    while (p->at < p->end && *p->at != '"' && *p->at >= ' ') {
        if (size + 1 == capacity) return false;
        out[size++] = *p->at++;
    }
    out[size] = 0;
    return size && take(p, "\"");
}

static const char *line_end(const char *at) {
    while (*at && *at != '\n') ++at;
    return at;
}

static bool valid_name(const char *name) {
    size_t size = length(name);
    if (!size || name[0] == ' ' || name[size - 1] == ' ') return false;
    for (size_t i = 0; i < size; ++i)
        if (name[i] == '"') return false;
    return true;
}

static struct document *active(void) { return &tabs[current].source; }
static const char *tab_name(void) { return tabs[current].name; }

static int find_tab(const char *name) {
    for (unsigned i = 0; i < TAB_LIMIT; ++i)
        if (equal(tabs[i].name, name)) return i;
    return -1;
}

static int find_shortcut(const char *name) {
    for (unsigned i = 0; i < SHORTCUT_LIMIT; ++i)
        if (equal(shortcuts[i].name, name)) return i;
    return -1;
}

static bool dirty(void) {
    if (project_changed) return true;
    for (unsigned i = 0; i < TAB_LIMIT; ++i)
        if (tabs[i].name[0] && tabs[i].source.used != tabs[i].source.saved) return true;
    return false;
}

static void mark_saved(void) {
    project_changed = false;
    for (unsigned i = 0; i < TAB_LIMIT; ++i) tabs[i].source.saved = tabs[i].source.used;
}

struct entry {
    char name[NAME_BYTES];
    const char *source;
    size_t size;
};

static bool read_entry(struct parser *p, struct entry *entries, unsigned *count, unsigned limit) {
    if (*count == limit) return false;
    struct entry *entry = &entries[*count];
    if (!quoted(p, entry->name, sizeof entry->name) || !valid_name(entry->name) ||
        !take(p, " ")) return false;
    for (unsigned i = 0; i < *count; ++i)
        if (equal(entry->name, entries[i].name)) return false;
    if (p->at == p->end || *p->at < '0' || *p->at > '9') return false;
    size_t size = 0;
    while (p->at < p->end && *p->at >= '0' && *p->at <= '9') {
        size = size * 10 + (*p->at++ - '0');
        if (size > SONIA_TEXT_MAX) return false;
    }
    if (!take(p, "\n") || (size_t)(p->end - p->at) <= size) return false;
    entry->source = p->at;
    entry->size = size;
    p->at += size;
    if (!take(p, "\n")) return false;
    ++*count;
    return true;
}

static bool open_project(const char *source, size_t bytes) {
    struct entry pages[TAB_LIMIT], macros[SHORTCUT_LIMIT];
    unsigned page_count = 0, macro_count = 0;
    struct parser p = {source, source + bytes};
    if (take(&p, project_header)) {
        while (p.at < p.end) {
            if (take(&p, "tab ")) {
                if (!read_entry(&p, pages, &page_count, TAB_LIMIT)) return false;
            } else if (take(&p, "sts ")) {
                if (!read_entry(&p, macros, &macro_count, SHORTCUT_LIMIT)) return false;
            } else return false;
        }
        if (!page_count) return false;
    } else {
        pages[0] = (struct entry){"Main", source, bytes};
        page_count = 1;
    }

    for (unsigned i = 0; i < TAB_LIMIT; ++i) {
        if (i < page_count) {
            copy(tabs[i].name, pages[i].name);
            document_reset(&tabs[i].source, pages[i].source, pages[i].size);
        } else {
            tabs[i].name[0] = 0;
            document_reset(&tabs[i].source, "", 0);
        }
    }
    for (unsigned i = 0; i < SHORTCUT_LIMIT; ++i) {
        shortcuts[i].name[0] = 0;
        if (i >= macro_count) continue;
        copy(shortcuts[i].name, macros[i].name);
        for (size_t j = 0; j < macros[i].size; ++j) shortcuts[i].source[j] = macros[i].source[j];
        shortcuts[i].source[macros[i].size] = 0;
    }
    current = 0;
    tab_count = page_count;
    project_changed = false;
    return true;
}

static char *write_entry(char *out, const char *end, const char *kind,
                         const char *name, const char *source, size_t size) {
    char digits[6];
    unsigned n = 0;
    for (size_t value = size;; value /= 10) {
        digits[n++] = '0' + value % 10;
        if (value < 10) break;
    }
    if ((size_t)(end - out) < 9 + length(name) + n + size) return NULL;
    copy(out, kind);
    out += 5;
    copy(out, name);
    out += length(name);
    *out++ = '"';
    *out++ = ' ';
    while (n) *out++ = digits[--n];
    *out++ = '\n';
    for (size_t i = 0; i < size; ++i) *out++ = source[i];
    *out++ = '\n';
    return out;
}

static const char *pack_project(char *buffer) {
    struct parser p = {active()->text, active()->text + active()->size};
    bool has_shortcuts = false;
    for (unsigned i = 0; i < SHORTCUT_LIMIT; ++i)
        if (shortcuts[i].name[0]) has_shortcuts = true;
    if (tab_count == 1 && equal(tab_name(), "Main") && !has_shortcuts &&
        !take(&p, project_header)) return active()->text;
    copy(buffer, project_header);
    char *out = buffer + sizeof project_header - 1;
    const char *end = buffer + SONIA_TEXT_MAX;
    for (unsigned i = 0; i < TAB_LIMIT; ++i) {
        if (!tabs[i].name[0]) continue;
        struct document *source = &tabs[i].source;
        out = write_entry(out, end, "tab \"", tabs[i].name, source->text, source->size);
        if (!out) return NULL;
    }
    for (unsigned i = 0; i < SHORTCUT_LIMIT; ++i) {
        if (!shortcuts[i].name[0]) continue;
        struct shortcut *shortcut = &shortcuts[i];
        out = write_entry(out, end, "sts \"", shortcut->name, shortcut->source,
                          length(shortcut->source));
        if (!out) return NULL;
    }
    *out = 0;
    return buffer;
}

static const char *make_tab(const char *name) {
    if (find_tab(name) >= 0) return "Tab already exists";
    int slot = find_tab("");
    if (slot < 0) return "Tab limit reached";
    copy(tabs[slot].name, name);
    current = slot;
    ++tab_count;
    project_changed = true;
    return NULL;
}

static void cycle_tab(bool back) {
    do current = (current + (back ? TAB_LIMIT - 1 : 1)) % TAB_LIMIT;
    while (!tabs[current].name[0]);
}

static const char *remove_tab(const char *name) {
    int slot = find_tab(name);
    if (slot < 0) return "Tab not found";
    if (tab_count == 1) return "Keep at least one tab";
    tabs[slot].name[0] = 0;
    document_reset(&tabs[slot].source, "", 0);
    if (current == (unsigned)slot) cycle_tab(false);
    --tab_count;
    project_changed = true;
    return NULL;
}

static const char *tab_key(bool back) {
    if (tab_count > 1) cycle_tab(back);
    else {
        char name[NAME_BYTES] = "";
        if (!prompt("New tab name  ", name, sizeof name)) return NULL;
        if (!valid_name(name)) return "Use a name without quotes or outer spaces";
        return make_tab(name);
    }
    return NULL;
}

enum operation { EMPTY, INVALID, TAB_GO, TAB_MAKE, TAB_REMOVE, STS_RUN, STS_NEW, STS_REMOVE };

static enum operation command(struct parser p, char *name) {
    enum operation op;
    spaces(&p);
    if (p.at == p.end) return EMPTY;
    if (take(&p, "tab ")) {
        spaces(&p);
        if (take(&p, "mk ")) op = TAB_MAKE;
        else if (take(&p, "rm ")) op = TAB_REMOVE;
        else op = TAB_GO;
    } else if (take(&p, "sts ")) {
        spaces(&p);
        if (take(&p, "new ")) op = STS_NEW;
        else if (take(&p, "rm ")) op = STS_REMOVE;
        else op = STS_RUN;
    } else return INVALID;
    if (!quoted(&p, name, NAME_BYTES) || !valid_name(name)) return INVALID;
    spaces(&p);
    return p.at == p.end ? op : INVALID;
}

static const char *make_shortcut(const char *name) {
    if (find_shortcut(name) >= 0) return "Shortcut already exists";
    int slot = find_shortcut("");
    if (slot < 0) return "Shortcut limit reached";

    for (;;) {
        document_draw(&draft, "Shortcut Maker", name, NULL, draft.used != 0,
                      "  ^S Keep Esc Cancel  One command per line");
        int c = key();
        if (c == 27) {
            if (draft.size && !confirm("Discard shortcut?  Y/N")) continue;
            document_reset(&draft, "", 0);
            return "Shortcut canceled";
        }
        if (c != CTRL('s')) { document_key(&draft, c); continue; }

        const char *at = draft.text;
        while (*at) {
            const char *end = line_end(at);
            char arg[NAME_BYTES];
            if (command((struct parser){at, end}, arg) == INVALID) break;
            at = *end ? end + 1 : end;
        }
        if (*at) { document_message("Invalid command in shortcut"); continue; }
        copy(shortcuts[slot].name, name);
        copy(shortcuts[slot].source, draft.text);
        document_reset(&draft, "", 0);
        project_changed = true;
        return NULL;
    }
}

static const char *execute(enum operation op, const char *name);

static const char *run_shortcut(struct shortcut *shortcut) {
    if (shortcut->running) return "Shortcut calls itself";
    shortcut->running = true;
    const char *error = NULL;
    const char *at = shortcut->source;
    while (*at && !error) {
        const char *end = line_end(at);
        char name[NAME_BYTES];
        enum operation op = command((struct parser){at, end}, name);
        error = execute(op, name);
        at = *end ? end + 1 : end;
    }
    shortcut->running = false;
    return error;
}

static const char *execute(enum operation op, const char *name) {
    int slot;
    switch (op) {
    case TAB_GO:
        slot = find_tab(name);
        if (slot < 0) return "Tab not found";
        current = slot;
        return NULL;
    case TAB_MAKE: return make_tab(name);
    case TAB_REMOVE: return remove_tab(name);
    case STS_NEW: return make_shortcut(name);
    case STS_RUN:
    case STS_REMOVE:
        slot = find_shortcut(name);
        if (slot < 0) return "Shortcut not found";
        if (op == STS_RUN) return run_shortcut(&shortcuts[slot]);
        if (shortcuts[slot].running) return "Shortcut is running";
        shortcuts[slot].name[0] = 0;
        project_changed = true;
        return NULL;
    case EMPTY: return NULL;
    default: return "Invalid command. Use tab or sts with a quoted name.";
    }
}

static const char *console_command(void) {
    const char help[] = "tab [mk|rm] \"name\"   sts [new|rm] \"name\"";
    line(height - 2, "", help, sizeof help - 1, false);
    char input[96] = "", name[NAME_BYTES];
    if (!prompt("Sonia>  ", input, sizeof input)) return NULL;
    enum operation op = command((struct parser){input, input + length(input)}, name);
    const char *error = execute(op, name);
    return error ? error : "Command complete";
}

struct button {
    char target[NAME_BYTES], label[SONIA_TEXT_MAX + 1];
};

static bool symbol(struct parser *p, const char *token) {
    spaces(p);
    return take(p, token);
}

static bool parse_button(struct parser p, struct button *button) {
    if (!symbol(&p, "tab") || !symbol(&p, "(") || !symbol(&p, "[")) return false;
    spaces(&p);
    if (p.at < p.end && *p.at == '"') {
        if (!quoted(&p, button->target, sizeof button->target)) return false;
    } else {
        const char *start = p.at;
        while (p.at < p.end && *p.at != ']' && *p.at != '"') ++p.at;
        const char *end = p.at;
        while (end > start && end[-1] == ' ') --end;
        size_t size = end - start;
        if (!size || size >= sizeof button->target) return false;
        for (size_t i = 0; i < size; ++i) button->target[i] = start[i];
        button->target[size] = 0;
    }
    if (!symbol(&p, "]") || !symbol(&p, ")") || !symbol(&p, "(") ||
        !quoted(&p, button->label, sizeof button->label) || !symbol(&p, ")")) return false;
    spaces(&p);
    return p.at == p.end;
}

static const char *previous_line(const char *start, const char *at) {
    if (at > start) --at;
    while (at > start && at[-1] != '\n') --at;
    return at;
}

static void preview_line(unsigned row, const char *prefix, const char *text,
                         size_t size, bool inverse, bool visible) {
    static char rendered[SONIA_TEXT_MAX + 1];
    const char *at = text, *end = text + size;
    size_t used = 0;
    while (at < end) {
        if (*at == '/') {
            const char *content = at + 1;
            const char *marker = content;
            while (marker < end && *marker != '(' && *marker != '/') ++marker;
            struct parser p = {marker, end};
            if (marker > content && take(&p, "(flicker)/")) {
                while (content < marker) {
                    rendered[used++] = visible ? *content : ' ';
                    ++content;
                }
                at = p.at;
                continue;
            }
        }
        rendered[used++] = *at++;
    }
    line(row, prefix, rendered, used, inverse);
}

static void show_project(bool running) {
    static struct button button;
    const char *selected = active()->text, *top = selected, *feedback = NULL;
    unsigned first = running ? 0 : 1;
    unsigned last = running ? height - 1 : height - 2;
    unsigned row = first;
    bool visible = true;
    reset();
    for (;;) {
        if (!running) line(0, "Preview    ", tab_name(), length(tab_name()), true);
        const char *at = top;
        for (unsigned y = first; y <= last; ++y) {
            const char *end = line_end(at);
            if (parse_button((struct parser){at, end}, &button))
                preview_line(y, "", button.label, length(button.label), y == row, visible);
            else preview_line(y, "", at, end - at, false, visible);
            at = *end ? end + 1 : end;
        }
        if (!running) status(feedback ? feedback : "Up/Down Select  Enter Open  Tab Switch  ^P Back");
        else if (feedback) status(feedback);
        cursor(0, row);
        feedback = NULL;
        int c = call(SONIA_KEY, SONIA_KEY_SHIFT_TAP | SONIA_KEY_TIMED, 0, 0);
        if (!c) { visible = !visible; continue; }
        if (c == 27 || c == CTRL('p')) return;
        if (c == DOWN) {
            const char *end = line_end(selected);
            if (!*end) continue;
            selected = end + 1;
            if (row < last) ++row;
            else top = line_end(top) + 1;
        } else if (c == UP) {
            if (selected == active()->text) continue;
            selected = previous_line(active()->text, selected);
            if (row > first) --row;
            else top = selected;
        } else if (c == '\n') {
            if (!parse_button((struct parser){selected, line_end(selected)}, &button)) continue;
            feedback = execute(TAB_GO, button.target);
            if (feedback) continue;
            top = selected = active()->text;
            row = first;
        } else if (!running && (c == '\t' || c == BACK_TAB || c == SONIA_SHIFT_TAP)) {
            unsigned before = current;
            feedback = c == SONIA_SHIFT_TAP ? console_command() : tab_key(c == BACK_TAB);
            if (current != before || c == SONIA_SHIFT_TAP) {
                top = selected = active()->text;
                row = first;
            }
        }
    }
}

static void preview(void) { show_project(false); }
static void run_project(void) { show_project(true); }

static bool handle_key(int c) {
    if (c == SONIA_SHIFT_TAP) document_message(console_command());
    else if (c == '\t' || c == BACK_TAB) document_message(tab_key(c == BACK_TAB));
    else if (c == CTRL('p')) preview();
    else if (c == CTRL('t')) document_key(active(), '\t');
    else return false;
    return true;
}

int main(void) {
    static const struct document_mode mode = {
        active, open_project, pack_project, dirty, mark_saved, handle_key, tab_name, run_project
    };
    return edit_document("Compiler", &mode);
}
