#include "heap.h"
#include "text.h"
#include "internal.h"

struct file {
    struct node *node;
    size_t offset;
    bool writable;
};

static struct node root, system_dir, user_dir, tmp_dir;
static struct node root = {.parent = &root, .first = &system_dir};
static struct node system_dir = {.parent = &root, .next = &user_dir, .name = "system"};
static struct node user_dir = {.parent = &root, .next = &tmp_dir, .name = "user"};
static struct node tmp_dir = {.parent = &root, .name = "tmp"};

struct node *fs_root(void) { return &root; }
struct node *fs_parent(struct node *n) { return n->parent; }
struct node *fs_first(struct node *n) { return n->first; }
struct node *fs_next(struct node *n) { return n->next; }
const char *fs_name(struct node *n) { return n->name; }
bool fs_directory(struct node *n) { return !n->data; }


struct node *child(struct node *n, const char *name) {
    for (struct node *c = n->first; c; c = c->next)
        if (equal(c->name, name)) return c;
    return NULL;
}

// With a leaf buffer, resolve only the parent and validate the new name.
static struct node *walk(struct node *n, const char *path, char *leaf) {
    if (!*path) return NULL;
    if (*path == '/') n = &root;
    while (*path) {
        if (!n || n->data) return NULL;
        if (*path == '/') { ++path; continue; }
        char part[sizeof n->name];
        size_t i = 0;
        while (*path && *path != '/') {
            if (i == sizeof part - 1) return NULL;
            part[i++] = *path++;
        }
        part[i] = 0;
        if (leaf && !*path) {
            if (equal(part, ".") || equal(part, "..")) return NULL;
            copy(leaf, part);
            return n;
        }
        if (equal(part, "..")) n = n->parent;
        else if (!equal(part, ".")) n = child(n, part);
    }
    return leaf ? NULL : n;
}

struct node *fs_find(struct node *cwd, const char *path) {
    return walk(cwd, path, NULL);
}

static bool contains(struct node *ancestor, struct node *n) {
    while (n != ancestor && n != &root) n = n->parent;
    return n == ancestor;
}

static void attach(struct node *parent, struct node *n, const char *name) {
    copy(n->name, name);
    n->parent = parent;
    n->next = parent->first;
    parent->first = n;
}

static struct node **detach(struct node *n) {
    struct node **link = &n->parent->first;
    while (*link != n) link = &(*link)->next;
    *link = n->next;
    return link;
}

struct mount {
    struct node *root;
    bool read_only;
    enum result (*save)(struct node *);
};

static struct mount mounts[] = {
    {&root, true, NULL}, {&system_dir, true, NULL},
    {&user_dir, true, NULL}, {&tmp_dir, false, NULL}
};

static struct mount *mount_of(struct node *n) {
    while (n->parent != &root) n = n->parent;
    for (size_t i = 1; i < sizeof mounts / sizeof *mounts; ++i)
        if (mounts[i].root == n) return &mounts[i];
    return &mounts[0];
}

enum result fs_mount(const struct block_device *disk) {
    struct mount *m = mount_of(&user_dir);
    if (m->save || user_dir.first) return BUSY;
    enum result result = volume_load(disk, &user_dir);
    if (result == OK || result == READ_ONLY) {
        m->read_only = result == READ_ONLY;
        m->save = volume_save;
    }
    return result;
}

static enum result sync_mount(struct mount *m) {
    if (!m->save) return OK;
    enum result result = m->save(m->root);
    if (result == IO_ERROR) m->read_only = true;
    return result;
}

struct preferences fs_preferences(void) {
    return volume_preferences;
}

enum result fs_set_preferences(struct preferences value) {
    struct mount *m = mount_of(&user_dir);
    if (m->read_only) return READ_ONLY;
    struct preferences previous = volume_preferences;
    if (value.width == previous.width && value.height == previous.height &&
        value.text_size == previous.text_size) return OK;
    volume_preferences = value;
    enum result result = sync_mount(m);
    if (result != OK) volume_preferences = previous;
    return result;
}

struct node *insert_node(struct node *parent, const char *name, size_t bytes) {
    struct node *n = kmalloc(sizeof *n);
    if (!n) return NULL;
    n->data = bytes ? kmalloc(bytes) : NULL;
    if (bytes && !n->data) {
        kfree(n);
        return NULL;
    }
    if (bytes) n->data[0] = 0;
    n->length = n->references = 0;
    n->generation = n->record_offset = 0;
    n->previous = NULL;
    n->first = NULL;
    attach(parent, n, name);
    return n;
}

static void destroy(struct node *n) {
    kfree(n->data);
    kfree(n);
}

// insert_node prepends. Restore each sibling list once its last record arrives.
void restore_order(struct node *parent) {
    struct node *n = parent->first;
    parent->first = NULL;
    while (n) {
        struct node *next = n->next;
        n->next = parent->first;
        parent->first = n;
        n = next;
    }
}

void discard_tree(struct node *top) {
    struct node *n = top;
    while (n->first || n != top) {
        if (n->first) n = n->first;
        else {
            struct node *parent = n->parent;
            detach(n);
            destroy(n);
            n = parent;
        }
    }
}

enum result fs_open(struct node *cwd, const char *path, bool writable, struct file **out) {
    *out = NULL;
    struct node *n = fs_find(cwd, path);
    if (!n) return MISSING;
    if (!n->data) return IS_DIR;
    if (writable && mount_of(n)->read_only) return READ_ONLY;
    struct file *f = kmalloc(sizeof *f);
    if (!f) return NO_SPACE;
    *f = (struct file){n, 0, writable};
    ++n->references;
    *out = f;
    return OK;
}

enum result fs_replace_open(struct node *cwd, const char *path, struct file **out) {
    *out = NULL;
    struct file *f = kmalloc(sizeof *f);
    if (!f) return NO_SPACE;
    enum result result = fs_create(cwd, path, "");
    if (result != OK) {
        kfree(f);
        return result;
    }
    struct node *n = fs_find(cwd, path);
    *f = (struct file){n, 0, true};
    ++n->references;
    *out = f;
    return OK;
}

void fs_close(struct file *file) {
    --file->node->references;
    kfree(file);
}

size_t fs_read(struct file *file, char *buffer, size_t bytes) {
    struct node *n = file->node;
    size_t i = 0;
    while (i < bytes && file->offset < n->length)
        buffer[i++] = n->data[file->offset++];
    return i;
}

enum result fs_seek(struct file *file, size_t offset) {
    if (offset > file->node->length) return INVALID;
    file->offset = offset;
    return OK;
}

// Stage replacements so a failed commit leaves all open handles intact.
static enum result update(struct node *n, size_t offset, const char *text,
                          bool truncate, size_t *end) {
    struct mount *m = mount_of(n);
    if (m->read_only) return READ_ONLY;
    if (offset > n->length) return INVALID;
    size_t size = 0;
    while (text[size]) if (++size > FS_TEXT_MAX - offset) return NO_SPACE;
    char *old = n->data;
    size_t length = n->length;
    size_t needed = !truncate && length > offset + size ? length : offset + size;
    char *data = kmalloc(needed + 1);
    if (!data) return NO_SPACE;
    if (!truncate) copy(data, old);
    for (size_t i = 0; i < size; ++i) data[offset + i] = text[i];
    n->length = needed;
    data[n->length] = 0;
    n->data = data;
    n->previous = old;
    enum result result = sync_mount(m);
    n->previous = NULL;
    if (result != OK) {
        n->data = old;
        n->length = length;
        kfree(data);
    } else {
        *end = offset + size;
        kfree(old);
    }
    return result;
}

enum result fs_write(struct file *file, const char *text) {
    if (!file->writable) return READ_ONLY;
    return update(file->node, file->offset, text, false, &file->offset);
}

enum result fs_create(struct node *cwd, const char *path, const char *text) {
    char name[sizeof root.name];
    struct node *parent = walk(cwd, path, name);
    if (!parent) return INVALID;
    struct mount *m = mount_of(parent);
    if (m->read_only) return READ_ONLY;
    struct node *n = child(parent, name);
    if (n && !text) return EXISTS;
    if (n && !n->data) return IS_DIR;
    size_t length = 0;
    if (n) return update(n, 0, text, true, &length);
    if (text) while (text[length]) if (++length > FS_TEXT_MAX) return NO_SPACE;
    n = insert_node(parent, name, text ? length + 1 : 0);
    if (!n) return NO_SPACE;
    if (text) copy(n->data, text);
    n->length = length;
    enum result result = sync_mount(m);
    if (result != OK) {
        detach(n);
        destroy(n);
    }
    return result;
}

enum result fs_remove(struct node *cwd, const char *path) {
    struct node *n = fs_find(cwd, path);
    if (!n) return MISSING;
    struct mount *m = mount_of(n);
    if (n == m->root || m->read_only) return READ_ONLY;
    if (n->first || n->references || contains(n, cwd)) return BUSY;
    struct node **link = detach(n);
    enum result result = sync_mount(m);
    if (result != OK) *link = n;
    else destroy(n);
    return result;
}

struct file_info fs_info(struct node *n) {
    struct mount *m = mount_of(n);
    struct file_info info = {.read_only = m->read_only, .size = n->length};
    if (fs_directory(n))
        for (struct node *entry = n->first; entry; entry = entry->next) ++info.size;
    if (m->save == volume_save) {
        info.capacity = volume_capacity();
        info.free_bytes = info.capacity - volume_used();
    }
    return info;
}

// Walk source and clone in parallel, reversing each prepended list on ascent.
static bool clone_tree(struct node *source, struct node *stage, const char *name) {
    struct node *n = source, *parent = stage;
    for (;;) {
        struct node *clone = insert_node(parent, name, n->data ? n->length + 1 : 0);
        if (!clone) return false;
        if (n->data) copy(clone->data, n->data);
        clone->length = n->length;
        if (n->first) {
            parent = clone;
            n = n->first;
        } else {
            while (n != source && !n->next) {
                restore_order(parent);
                parent = parent->parent;
                n = n->parent;
            }
            if (n == source) return true;
            n = n->next;
        }
        name = n->name;
    }
}

enum result fs_copy(struct node *cwd, const char *from, const char *to) {
    struct node *source = fs_find(cwd, from);
    if (!source) return MISSING;
    if (source == mount_of(source)->root || fs_program(source)) return READ_ONLY;
    char name[sizeof root.name];
    struct node *parent = walk(cwd, to, name);
    if (!parent || contains(source, parent)) return INVALID;
    struct mount *dst = mount_of(parent);
    if (dst->read_only) return READ_ONLY;
    if (child(parent, name)) return EXISTS;

    struct node stage;
    stage.first = NULL;
    if (!clone_tree(source, &stage, name)) {
        discard_tree(&stage);
        return NO_SPACE;
    }
    struct node *clone = stage.first;
    attach(parent, clone, name);
    enum result result = sync_mount(dst);
    if (result != OK) {
        detach(clone);
        discard_tree(clone);
        destroy(clone);
    }
    return result;
}

enum result fs_move(struct node *cwd, const char *from, const char *to) {
    struct node *n = fs_find(cwd, from);
    if (!n) return MISSING;
    char name[sizeof root.name], old_name[sizeof root.name];
    struct node *parent = walk(cwd, to, name);
    if (!parent) return INVALID;
    struct mount *src = mount_of(n), *dst = mount_of(parent);
    if (n == src->root || src->read_only || dst->read_only) return READ_ONLY;
    if (child(parent, name)) return EXISTS;
    if (contains(n, parent)) return INVALID;
    // Only one side may require a durable commit.
    if (src != dst && src->save && dst->save) return INVALID;
    struct node *old_parent = n->parent;
    copy(old_name, n->name);
    struct node **link = detach(n);
    attach(parent, n, name);
    enum result result = sync_mount(src->save ? src : dst);
    if (result != OK) {
        detach(n);
        copy(n->name, old_name);
        n->parent = old_parent;
        n->next = *link;
        *link = n;
    }
    return result;
}

bool fs_publish(const char *name, void *data, size_t size, bool tool) {
    if (!*name || equal(name, ".") || equal(name, "..") || child(&system_dir, name))
        return false;
    for (size_t i = 0; name[i]; ++i)
        if (i >= sizeof root.name - 1 || name[i] == '/') return false;
    struct node *n = insert_node(&system_dir, name, 0);
    if (!n) return false;
    n->data = data;
    n->length = size;
    n->tool = tool;
    return true;
}

const unsigned char *fs_image(struct node *n, size_t *size) {
    *size = n->length;
    return (const unsigned char *)n->data;
}

bool fs_program(struct node *node) {
    return node->parent == &system_dir && node->data;
}

bool fs_tool(struct node *node) {
    return node->tool;
}
