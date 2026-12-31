#include "process.h"
#include "text.h"
#include "console.h"
#include "machine.h"
#include "pages.h"
#include "fs.h"
#include "settings.h"
#include <sonia/abi.h>

static struct node *cwd;
static const struct {
    const char *name;
    // A null suffix means this spelling is already shown on another help line.
    const char *help_suffix;
} commands[] = {
    {"ls", " [path|/pgm|/tl]"},
    {"cd", " path"},
    {"pwd", ""},
    {"mkdir", " path"},
    {"write", " path \"text\""},
    {"cat", " path"},
    {"cp", " source destination"},
    {"stat", " [path]"},
    {"mv", " source destination"},
    {"rm", " path"},
    {"mem", ""},
    {"op", " path [argument]"},
    {"options", ""},
    {"res", " [WIDTHxHEIGHT|save|reset]"},
    {"textsize", " [PIXELS|auto|save|reset]"},
    {"shutdown", " (or sd)"},
    {"sd", NULL},
    {"restart", " (or rs)"},
    {"rs", NULL},
    {"cl", NULL},
    {"help", ""},
    {"clear", " (or cl)"},
};

static size_t length(const char *s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void number(size_t n) {
    char buf[21];
    char *p = buf + sizeof buf;
    *--p = 0;
    do { *--p = '0' + n % 10; } while ((n /= 10));
    output(p);
}

static void pwd(void) {
    // Walk iteratively so deep directory paths cannot exhaust the kernel stack.
    size_t depth = 0;
    for (struct node *n = cwd; n != fs_root(); n = fs_parent(n)) ++depth;
    if (!depth) output("/");
    while (depth) {
        struct node *n = cwd;
        for (size_t i = 1; i < depth; ++i) n = fs_parent(n);
        output("/");
        output(fs_name(n));
        --depth;
    }
    output("\n");
}

static enum result run(const char *path, const char *argument) {
    static char project_path[SONIA_PATH_BYTES];
    for (;;) {
        struct node *program;
        if (equal(path, "editor") || equal(path, "Editor"))
            program = fs_find(cwd, "/system/editor");
        else if (equal(path, "files") || equal(path, "Files"))
            program = fs_find(cwd, "/system/files");
        else if (equal(path, "compiler") || equal(path, "Compiler"))
            program = fs_find(cwd, "/system/compiler");
        else if (equal(path, "browser") || equal(path, "Browser"))
            program = fs_find(cwd, "/system/browser");
        else if (equal(path, "options") || equal(path, "Options"))
            program = fs_find(cwd, "/system/options");
        else program = fs_find(cwd, path);
        if (!program) return MISSING;
        if (!fs_program(program)) {
            if (argument) return INVALID;
            size_t n = length(path);
            bool project = !fs_directory(program) && n >= 3 && equal(path + n - 3, ".hx");
            if (project) {
                if (n + 2 > sizeof project_path) return INVALID;
                project_path[0] = '\n';
                for (size_t i = 0; i <= n; ++i) project_path[i + 1] = path[i];
                argument = project_path;
            } else argument = path;
            program = fs_find(cwd, fs_directory(program) ? "/system/files" :
                              project ? "/system/compiler" : "/system/editor");
            if (!program) return MISSING;
        }
        unsigned status = 0;
        enum launch_result result = launch(cwd, program, argument, &status);
        if (result == REPLACE_PROCESS) {
            path = launch_path();
            argument = NULL;
            continue;
        }
        if (cursor_column()) output("\n");
        if (result == BAD_IMAGE) output("Invalid executable\n");
        else if (result == NO_MEMORY) output("Out of memory\n");
        else if (result == USER_FAULT) output("Program fault\n");
        else if (result == INTERRUPTED) output("Interrupted\n");
        else if (status) {
            output("Exit ");
            number(status);
            output("\n");
        }
        return OK;
    }
}

static unsigned dimension(const char **text) {
    unsigned n = 0;
    while (**text >= '0' && **text <= '9') {
        n = n * 10 + *(*text)++ - '0';
        if (n > UINT16_MAX) return 0;
    }
    return n;
}

static enum result display_result(enum result result) {
    if (result != OK) output("Display setting applied but not saved. ");
    return result;
}

static enum result resolution(const char *spec) {
    struct preferences saved = fs_preferences();
    if (spec && equal(spec, "save")) {
        saved.width = console_width();
        saved.height = console_height();
        return fs_set_preferences(saved);
    }
    if (spec && equal(spec, "reset")) {
        if (!console_default()) return IO_ERROR;
        if (!saved.width) return OK;
        saved.width = saved.height = 0;
        return display_result(fs_set_preferences(saved));
    }
    if (spec) {
        unsigned width = dimension(&spec);
        if (!width || (*spec != 'x' && *spec != 'X')) return INVALID;
        ++spec;
        unsigned height = dimension(&spec);
        if (!height || *spec) return INVALID;
        enum result result = set_resolution(width, height);
        if (result == INVALID) {
            output("Unsupported resolution\n");
            return OK;
        }
        return display_result(result);
    } else {
        number(console_width());
        output("x");
        number(console_height());
        output("\n");
    }
    return OK;
}

static enum result text_size(const char *spec) {
    unsigned requested = console_requested_size();
    if (!spec) {
        number(console_text_size());
        output(" px");
        if (!requested) output(" (auto)");
        else if (requested != console_text_size()) {
            output(" (requested ");
            number(requested);
            output(")");
        }
        output(", range 8-");
        number(console_text_limit());
        output("\n");
        return OK;
    }
    struct preferences saved = fs_preferences();
    if (equal(spec, "save")) {
        saved.text_size = requested;
        return fs_set_preferences(saved);
    }
    unsigned pixels = 0;
    if (!equal(spec, "auto") && !equal(spec, "reset")) {
        pixels = dimension(&spec);
        if (*spec || pixels < 8 || pixels > console_text_limit()) return INVALID;
    }
    enum result result = set_text_size(pixels);
    if (console_requested_size() != pixels) return result;
    return display_result(result);
}

static enum result execute(char *line) {
    char *arg[3];
    unsigned count = 0;
    while (*line) {
        if (*line == ' ') { ++line; continue; }
        if (count == 3) return INVALID;
        bool quote = *line == '"';
        if (quote) ++line;
        arg[count++] = line;
        while (*line && *line != (quote ? '"' : ' ')) ++line;
        if (quote && (!*line || (line[1] && line[1] != ' '))) return INVALID;
        if (*line) *line++ = 0;
    }
    if (!count) return OK;
    const char *cmd = arg[0];
    if (equal(cmd, "help") && count == 1) {
        for (size_t i = 0; i < sizeof commands / sizeof *commands; ++i) {
            if (!commands[i].help_suffix) continue;
            output(commands[i].name);
            output(commands[i].help_suffix);
            output("\n");
        }
    } else if ((equal(cmd, "clear") || equal(cmd, "cl")) && count == 1) clear();
    else if ((equal(cmd, "shutdown") || equal(cmd, "sd")) && count == 1) {
        machine_shutdown();
        output("Shutdown unavailable\n");
    } else if ((equal(cmd, "restart") || equal(cmd, "rs")) && count == 1) machine_restart();
    else if (equal(cmd, "options") && count == 1) return run("options", NULL);
    else if (equal(cmd, "res") && count <= 2)
        return resolution(count == 2 ? arg[1] : NULL);
    else if (equal(cmd, "textsize") && count <= 2)
        return text_size(count == 2 ? arg[1] : NULL);
    else if (equal(cmd, "op") && (count == 2 || count == 3))
        return run(arg[1], count == 3 ? arg[2] : NULL);
    else if (equal(cmd, "mem") && count == 1) {
        number(pages_free() * (PAGE_SIZE / 1024));
        output(" KiB free\n");
    } else if (equal(cmd, "pwd") && count == 1) pwd();
    else if (equal(cmd, "ls") && count <= 2) {
        const char *path = count == 2 ? arg[1] : NULL;
        bool tools = path && equal(path, "/tl");
        bool programs = path && equal(path, "/pgm");
        if (tools || programs) path = "/system";
        struct node *dir = path ? fs_find(cwd, path) : cwd;
        if (!dir) return MISSING;
        if (!fs_directory(dir)) return NOT_DIR;
        for (struct node *n = fs_first(dir); n; n = fs_next(n)) {
            if ((tools || programs) && (!fs_program(n) || fs_tool(n) != tools)) continue;
            output(fs_name(n));
            output(fs_directory(n) ? "/\n" : "\n");
        }
    } else if (equal(cmd, "cd") && count == 2) {
        struct node *n = fs_find(cwd, arg[1]);
        if (!n) return MISSING;
        if (!fs_directory(n)) return NOT_DIR;
        cwd = n;
    } else if (equal(cmd, "cat") && count == 2) {
        struct file *file;
        enum result result = fs_open(cwd, arg[1], false, &file);
        if (result != OK) return result;
        char buf[256];
        size_t count;
        while ((count = fs_read(file, buf, sizeof buf - 1))) {
            buf[count] = 0;
            output(buf);
        }
        fs_close(file);
        output("\n");
    } else if (equal(cmd, "stat") && count <= 2) {
        struct node *n = count == 2 ? fs_find(cwd, arg[1]) : cwd;
        if (!n) return MISSING;
        struct file_info info = fs_info(n);
        output(fs_directory(n) ? "Directory  " : fs_program(n) ? "Program  " : "File  ");
        number(info.size);
        if (fs_directory(n)) output(info.size == 1 ? " entry" : " entries");
        else output(info.size == 1 ? " byte" : " bytes");
        if (info.read_only) output("  Read only");
        if (info.capacity) {
            output("  ");
            number(info.free_bytes);
            output(" of ");
            number(info.capacity);
            output(" bytes free");
        }
        output("\n");
    } else if (equal(cmd, "cp") && count == 3) return fs_copy(cwd, arg[1], arg[2]);
    else if (equal(cmd, "mkdir") && count == 2) return fs_create(cwd, arg[1], NULL);
    else if (equal(cmd, "write") && count == 3) return fs_create(cwd, arg[1], arg[2]);
    else if (equal(cmd, "mv") && count == 3) return fs_move(cwd, arg[1], arg[2]);
    else if (equal(cmd, "rm") && count == 2) return fs_remove(cwd, arg[1]);
    else {
        for (size_t i = 0; i < sizeof commands / sizeof *commands; ++i)
            if (equal(cmd, commands[i].name)) return INVALID;
        output("Unknown command\n");
    }
    return OK;
}

enum { LINE_BYTES = PAGE_SIZE };

static bool read_line(char *line) {
    static char previous[LINE_BYTES];
    const size_t visible = console_columns() - 2;
    size_t pos = 0, size = 0, drawn = 0, offset = 0;
    int completion = -1;
    const int total = sizeof commands / sizeof *commands;
    line[0] = 0;
    output("> ");
    for (;;) {
        unsigned y = cursor_row();
        if (pos < offset) offset = pos;
        if (pos >= offset + visible) offset = pos - visible + 1;
        size_t shown = size - offset;
        if (shown > visible) shown = visible;
        for (size_t i = 0; i < shown || i < drawn; ++i)
            cell(i + 2, y, i < shown ? line[offset + i] : ' ', false);
        drawn = shown;
        position(pos - offset + 2, y);
        int key = keyboard_read();
        if (key == INPUT_OVERFLOW) {
            output("\nInput overflow\n");
            while ((key = keyboard_read()) != '\n' && key != 27) {}
            return false;
        }
        if (key != '\t' && key != BACK_TAB) completion = -1;
        if (key == '\n') {
            log_text(line);
            output("\n");
            if (size) copy(previous, line);
            return true;
        }
        if (key == 27 || key == 3 || key == DOWN) {
            size = pos = 0;
        } else if (key == UP) {
            copy(line, previous);
            size = pos = length(line);
        } else if (key == '\t' || key == BACK_TAB) {
            if (completion < 0 && size) continue;
            if (completion < 0) completion = key == '\t' ? 0 : total - 1;
            else completion = (completion + (key == '\t' ? 1 : total - 1)) % total;
            copy(line, commands[completion].name);
            size = pos = length(line);
        } else if (key == HOME || key == 1) pos = 0;
        else if (key == END || key == 5) pos = size;
        else if (key == LEFT && pos) --pos;
        else if (key == RIGHT && pos < size) ++pos;
        else if ((key == '\b' && pos) || (key == DELETE_KEY && pos < size)) {
            if (key == '\b') --pos;
            for (size_t i = pos; i < size; ++i) line[i] = line[i + 1];
            --size;
        } else if (key >= 32 && key < 127) {
            if (size == LINE_BYTES - 1) {
                output("\nLine too long\n");
                while ((key = keyboard_read()) != '\n' && key != 27) {}
                return false;
            }
            for (size_t i = size; i > pos; --i) line[i] = line[i - 1];
            line[pos++] = key;
            ++size;
        }
        line[size] = 0;
    }
}

_Noreturn void shell(void) {
    static const char *const errors[] = {
        "", "Not found\n", "Exists\n", "Read only\n", "Invalid argument\n",
        "Not a directory\n", "Is a directory\n", "Busy\n", "No space\n", "Disk error\n"
    };
    cwd = fs_find(fs_root(), "/user");
    for (;;) {
        static char line[LINE_BYTES];
        if (!read_line(line)) continue;
        enum result result = execute(line);
        if (result != OK) output(errors[result]);
    }
}
