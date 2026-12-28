#include "ui.h"

static char directory[LIMIT], selected[LIMIT], target[LIMIT], input[LIMIT];
static struct sonia_entry entry;
static size_t position, top;
static const char *message;

static long item(size_t index) {
    entry.index = index;
    return path_call(SONIA_LIST, directory, &entry);
}

static bool join(char *out, const char *name) {
    size_t n = length(directory);
    if (name[0] == '/') {
        copy(out, name);
        return true;
    }
    if (n + (n > 1) + length(name) >= LIMIT) {
        message = "Path too long";
        return false;
    }
    copy(out, directory);
    if (n > 1) out[n++] = '/';
    copy(out + n, name);
    return true;
}

static void visit(const char *path) {
    long result = path_call(SONIA_PATH, path, target);
    if (result >= 0) {
        entry.index = 0;
        result = path_call(SONIA_LIST, target, &entry);
    }
    if (result < 0) { message = error_text(result); return; }
    copy(directory, target);
    top = position = 0;
}

static long render(void) {
    if (position < top) top = position;
    if (position - top >= (height - 2)) top = position - (height - 2) + 1;
    size_t len = length(directory);
    size_t skip = len > WIDTH - 9 ? len - (WIDTH - 9) : 0;
    line(0, "Files    ", directory + skip, len - skip, false);
    long current = 0;
    bool more = true;
    for (unsigned i = 0; i < (height - 2); ++i) {
        long type = more ? item(top + i) : 0;
        more = type > 0;
        if (type < 0) message = error_text(type);
        bool active = more && position == top + i;
        if (active && join(selected, entry.name)) current = type;
        char label[257];
        size_t size = 0;
        if (more) {
            copy(label, entry.name);
            size = length(label);
            if (type == SONIA_DIRECTORY) label[size++] = '/';
        }
        line(i + 1, "", label, size, active);
    }
    status(message ? message : "Tab Storage   ^N File   ^G Directory   ^R Move   ^D Delete   Esc Close");
    message = NULL;
    cursor(WIDTH - 1, 1 + position - top);
    return current;
}

static void storage(bool backward) {
    static const char *const mounts[] = {"/user", "/system", "/tmp"};
    unsigned i = 0;
    while (i < 3) {
        size_t j = 0;
        while (mounts[i][j] && directory[j] == mounts[i][j]) ++j;
        if (!mounts[i][j] && (!directory[j] || directory[j] == '/')) break;
        ++i;
    }
    if (i == 3) visit(mounts[backward ? 2 : 0]);
    else visit(mounts[(i + (backward ? 2 : 1)) % 3]);
}

static void create(bool folder) {
    input[0] = 0;
    if (!prompt(folder ? "Directory  " : "File  ", input, LIMIT) || !join(target, input))
        return;
    long result;
    if (folder) result = path_call(SONIA_MKDIR, target, NULL);
    else {
        // A new file must never truncate an existing document.
        result = path_call(SONIA_PATH, target, selected);
        if (result >= 0) result = SONIA_EXISTS;
        else if (result == SONIA_MISSING) result = change(SONIA_SAVE, target, "");
    }
    if (result < 0) message = error_text(result);
    else position = top = 0;
}

int main(void) {
    reset();
    copy(directory, "/");
    if (call(SONIA_ARGUMENT, (uintptr_t)input, LIMIT, 0) <= 0) copy(input, ".");
    visit(input);
    for (;;) {
        long type = render();
        int c = key();
        if (c == 27) break;
        if (c == UP && position) --position;
        else if (c == DOWN && item(position + 1) > 0) ++position;
        else if (c == HOME) position = 0;
        else if (c == END) {
            while (item(position + 1) > 0) ++position;
        } else if (c == '\t' || c == BACK_TAB) storage(c == BACK_TAB);
        else if (c == LEFT || c == '\b') {
            if (!equal(directory, "/")) {
                size_t n = length(directory);
                while (n > 1 && directory[n - 1] != '/') --n;
                directory[n == 1 ? 1 : n - 1] = 0;
                position = top = 0;
            }
        } else if (type && (c == '\n' || c == RIGHT)) {
            if (type == SONIA_DIRECTORY) visit(selected);
            else if (c == '\n') {
                reset();
                message = error_text(path_call(SONIA_LAUNCH, selected, NULL));
            }
        } else if (c == CTRL('g') || c == CTRL('n')) create(c == CTRL('g'));
        else if (type && c == CTRL('r')) {
            input[0] = 0;
            if (!prompt("Move to  ", input, LIMIT) || !join(target, input)) continue;
            long result = change(SONIA_MOVE, selected, target);
            if (result < 0) message = error_text(result);
            else position = top = 0;
        } else if (type && c == CTRL('d') && confirm("Delete selection?  Y/N")) {
            long result = path_call(SONIA_REMOVE, selected, NULL);
            if (result < 0) message = error_text(result);
            else if (position && !item(position)) --position;
        } else if (c == OVERFLOW) message = "Input overflow";
    }
    reset();
    return 0;
}
