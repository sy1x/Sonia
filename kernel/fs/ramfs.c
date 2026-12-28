#include "heap.h"
#include "text.h"
#include "internal.h"
#include "pages.h"

struct file {
    struct node *node;
    size_t offset;
    bool writable;
};

static struct node root, system_dir, user_dir, tmp_dir;
static struct node root = {&root, NULL, &system_dir, NULL, "", 0, 0};
static struct node system_dir = {&root, &user_dir, NULL, NULL, "system", 0, 0};
static struct node user_dir = {&root, &tmp_dir, NULL, NULL, "user", 0, 0};
static struct node tmp_dir = {&root, NULL, NULL, NULL, "tmp", 0, 0};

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

static void detach(struct node *n) {
    struct node **link = &n->parent->first;
    while (*link != n) link = &(*link)->next;
    *link = n->next;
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
    if (result == OK) {
        m->read_only = false;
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

struct node *insert_node(struct node *parent, const char *name, bool file) {
    struct node *n = kmalloc(sizeof *n);
    if (!n) return NULL;
    n->data = file ? kmalloc(PAGE_SIZE) : NULL;
    if (file && !n->data) {
        kfree(n);
        return NULL;
    }
    if (file) n->data[0] = 0;
    n->length = n->references = 0;
    n->first = NULL;
    attach(parent, n, name);
    return n;
}

static void destroy(struct node *n) {
    kfree(n->data);
    kfree(n);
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
    while (text[size]) if (++size >= PAGE_SIZE - offset) return NO_SPACE;
    char *old = n->data;
    size_t length = n->length;
    char *data = kmalloc(PAGE_SIZE);
    if (!data) return NO_SPACE;
    if (!truncate) copy(data, old);
    for (size_t i = 0; i < size; ++i) data[offset + i] = text[i];
    if (truncate || offset + size > length) n->length = offset + size;
    data[n->length] = 0;
    n->data = data;
    enum result result = sync_mount(m);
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
    if (text) while (text[length]) if (++length >= PAGE_SIZE) return NO_SPACE;
    n = insert_node(parent, name, text != NULL);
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
    detach(n);
    enum result result = sync_mount(m);
    if (result != OK) attach(n->parent, n, n->name);
    else destroy(n);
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
    detach(n);
    attach(parent, n, name);
    enum result result = sync_mount(src->save ? src : dst);
    if (result != OK) {
        detach(n);
        attach(old_parent, n, old_name);
    }
    return result;
}

bool fs_publish(const char *name, void *data, size_t size) {
    if (!*name || equal(name, ".") || equal(name, "..") || child(&system_dir, name))
        return false;
    for (size_t i = 0; name[i]; ++i)
        if (i >= sizeof root.name - 1 || name[i] == '/') return false;
    struct node *n = insert_node(&system_dir, name, false);
    if (!n) return false;
    n->data = data;
    n->length = size;
    return true;
}

const unsigned char *fs_image(struct node *n, size_t *size) {
    *size = n->length;
    return (const unsigned char *)n->data;
}

bool fs_program(struct node *node) {
    return node->parent == &system_dir && node->data;
}
