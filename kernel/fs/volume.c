#include "internal.h"
#include "heap.h"
#include "pages.h"
#include "text.h"

// Little-endian volume v1. Each half has one header and an independent tree.
struct header {
    uint64_t magic, generation;
    uint32_t bytes, data_crc, header_crc;
    unsigned char reserved[484];
};
_Static_assert(sizeof(struct header) == SECTOR_BYTES, "volume header");
#define MAGIC 0x3130534641494e53ull
static const struct block_device *device;
static uint32_t active;
static uint64_t generation;

static uint32_t crc(const void *data, size_t size) {
    const unsigned char *p = data;
    uint32_t value = UINT32_MAX;
    while (size--) {
        value ^= *p++;
        for (unsigned i = 0; i < 8; ++i)
            value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0);
    }
    return ~value;
}

static size_t rounded(size_t bytes) {
    return (bytes + SECTOR_BYTES - 1) & ~(size_t)(SECTOR_BYTES - 1);
}

static size_t capacity(void) {
    return (size_t)(device->sectors / 2 - 1) * SECTOR_BYTES;
}

// Preorder records contain depth, name size and text size including NUL.
// A zero text size denotes a directory.
struct record {
    uint32_t depth;
    uint16_t name, text;
} __attribute__((packed));

static size_t encode(struct node *root, unsigned char *out) {
    size_t bytes = 0;
    unsigned depth = 0;
    struct node *n = root->first;
    while (n) {
        size_t name = 0;
        while (n->name[name]) ++name;
        size_t text = n->data ? n->length + 1 : 0;
        if (out) {
            struct record *r = (void *)(out + bytes);
            r->depth = depth;
            r->name = name;
            r->text = text;
            unsigned char *p = out + bytes + sizeof *r;
            for (size_t i = 0; i < name; ++i) p[i] = n->name[i];
            for (size_t i = 0; i < text; ++i) p[name + i] = n->data[i];
        }
        bytes += sizeof(struct record) + name + text;
        if (n->first) {
            ++depth;
            n = n->first;
        } else {
            while (!n->next) {
                n = n->parent;
                if (n == root) return bytes;
                --depth;
            }
            n = n->next;
        }
    }
    return bytes;
}

// insert_node prepends. Restore each sibling list once its last record arrives.
static void restore_order(struct node *parent) {
    struct node *n = parent->first;
    parent->first = NULL;
    while (n) {
        struct node *next = n->next;
        n->next = parent->first;
        parent->first = n;
        n = next;
    }
}

static enum result decode(struct node *root, const unsigned char *p, size_t bytes) {
    struct node *parent = root, *last = NULL;
    unsigned depth = 0;
    while (bytes) {
        if (bytes < sizeof(struct record)) return INVALID;
        const struct record *r = (const void *)p;
        size_t size = sizeof *r + r->name + r->text;
        if (size > bytes || !r->name || r->name > 255 || r->text > PAGE_SIZE) return INVALID;
        if (r->depth > depth) {
            if (!last || last->data || r->depth != depth + 1) return INVALID;
            parent = last;
            ++depth;
        }
        while (depth > r->depth) {
            restore_order(parent);
            parent = parent->parent;
            --depth;
        }
        char name[256];
        const unsigned char *s = p + sizeof *r;
        for (unsigned i = 0; i < r->name; ++i) {
            if (!s[i] || s[i] == '/') return INVALID;
            name[i] = s[i];
        }
        name[r->name] = 0;
        if (equal(name, ".") || equal(name, "..") || child(parent, name)) return INVALID;
        last = insert_node(parent, name, r->text != 0);
        if (!last) return NO_SPACE;
        if (r->text) {
            const unsigned char *text = s + r->name;
            if (text[r->text - 1]) return INVALID;
            for (size_t i = 0; i + 1 < r->text; ++i)
                if (!text[i]) return INVALID;
            copy(last->data, (const char *)text);
            last->length = r->text - 1;
        }
        p += size;
        bytes -= size;
    }
    for (;;) {
        restore_order(parent);
        if (parent == root) break;
        parent = parent->parent;
    }
    return OK;
}

static enum result restore(struct node *root, uint32_t slot, const struct header *h) {
    unsigned char *buf = kmalloc(rounded(h->bytes));
    if (h->bytes && !buf) return NO_SPACE;
    for (size_t i = 0; i < h->bytes; i += SECTOR_BYTES) {
        if (!device->read(slot + 1 + i / SECTOR_BYTES, buf + i)) {
            kfree(buf);
            return IO_ERROR;
        }
    }
    enum result result = crc(buf, h->bytes) == h->data_crc ? decode(root, buf, h->bytes) : INVALID;
    kfree(buf);
    if (result != OK) discard_tree(root);
    else {
        generation = h->generation;
        active = slot;
    }
    return result;
}

enum result volume_load(const struct block_device *disk, struct node *root) {
    if (!disk || disk->sectors < 4 || disk->sectors % 2) return IO_ERROR;
    device = disk;
    struct header h[2];
    for (unsigned i = 0; i < 2; ++i) {
        if (!disk->read(i * (disk->sectors / 2), &h[i])) return IO_ERROR;
        if (h[i].magic != MAGIC || h[i].bytes > capacity() ||
            h[i].header_crc != crc(&h[i], offsetof(struct header, header_crc)))
            h[i].generation = 0;
    }
    unsigned newest = h[1].generation > h[0].generation;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned index = newest ^ i;
        if (!h[index].generation) continue;
        enum result result = restore(root, index * (disk->sectors / 2), &h[index]);
        if (result != INVALID) return result;
    }
    return INVALID;
}

enum result volume_save(struct node *root) {
    size_t bytes = encode(root, NULL);
    if (bytes > capacity() || bytes > UINT32_MAX || generation == UINT64_MAX) return NO_SPACE;
    unsigned char *buf = kmalloc(rounded(bytes));
    if (bytes && !buf) return NO_SPACE;
    encode(root, buf);
    for (size_t i = bytes; i < rounded(bytes); ++i) buf[i] = 0;
    struct header h;
    h.magic = MAGIC;
    h.generation = generation + 1;
    h.bytes = bytes;
    h.data_crc = crc(buf, bytes);
    h.header_crc = crc(&h, offsetof(struct header, header_crc));
    for (size_t i = 0; i < sizeof h.reserved; ++i) h.reserved[i] = 0;

    // Publish the new generation only after all its data reaches the device.
    uint32_t slot = active ? 0 : device->sectors / 2;
    for (size_t i = 0; i < bytes; i += SECTOR_BYTES) {
        if (!device->write(slot + 1 + i / SECTOR_BYTES, buf + i)) {
            kfree(buf);
            return IO_ERROR;
        }
    }
    kfree(buf);
    if (!device->flush() || !device->write(slot, &h) || !device->flush()) return IO_ERROR;
    active = slot;
    generation = h.generation;
    return OK;
}
