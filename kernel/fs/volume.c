#include "internal.h"
#include "heap.h"
#include "text.h"
#include "machine.h"

#define LEGACY 0x3130534641494e53ull
#define CHAIN 0x3230534641494e53ull
#define MAGIC 0x3330534641494e53ull
#define SETTINGS_TAG 0x31534552u
#define TEXT_TAG 0x5854u  // TX followed by a 16-bit cell size.

struct block {
    uint32_t lba, checksum;
} __attribute__((packed));

enum {
    ROOTS = (SECTOR_BYTES - 40) / sizeof(struct block),
    FANOUT = SECTOR_BYTES / sizeof(struct block),
    // The byte length is 32 bits. Each additional level consumes six bits.
    MAX_LEVELS = 1 + (32 - 9 + 5) / 6
};

// All versions keep their headers at LBA 0 and at the disk midpoint.
struct header {
    uint64_t magic, generation;
    uint32_t bytes, data_crc, header_crc;
    struct {
        uint32_t tag;
        struct { uint16_t width, height; } mode;
    } settings;
    uint32_t settings_crc;
    struct block roots[ROOTS];
};

struct index_sector {
    uint32_t next;
    unsigned char data[SECTOR_BYTES - sizeof(uint32_t)];
};

struct record {
    uint32_t depth;
    uint16_t name, text;
} __attribute__((packed));

_Static_assert(sizeof(struct header) == SECTOR_BYTES, "volume header");
_Static_assert(sizeof(struct index_sector) == SECTOR_BYTES, "index sector");

struct layer {
    struct block *refs;
    size_t count;
};

struct allocation {
    struct block *references;
    struct layer layers[MAX_LEVELS];
    size_t bytes;
    unsigned depth;
    unsigned char *map, *index;
    size_t sectors;
    uint32_t cursor;
};

static const struct block_device *device;
static struct allocation current;
static uint32_t active;
static uint64_t generation;
static size_t committed_bytes;
struct preferences volume_preferences;

static uint32_t crc_update(uint32_t value, const void *data, size_t size) {
    const unsigned char *p = data;
    while (size--) {
        value ^= *p++;
        for (unsigned i = 0; i < 8; ++i)
            value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0);
    }
    return value;
}

static uint32_t crc(const void *data, size_t size) {
    return ~crc_update(UINT32_MAX, data, size);
}

static uint32_t header_crc(const struct header *h) {
    uint32_t value = crc_update(UINT32_MAX, h, offsetof(struct header, header_crc));
    if (h->magic == LEGACY) return ~value;
    // Protect the root references independently of display preferences.
    return ~crc_update(value, h->roots, h->magic == CHAIN ? 4 : sizeof h->roots);
}

static bool same(const void *a, const void *b, size_t bytes) {
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < bytes; ++i)
        if (x[i] != y[i]) return false;
    return true;
}

static size_t blocks(size_t bytes) {
    return (bytes + SECTOR_BYTES - 1) / SECTOR_BYTES;
}

size_t volume_used(void) { return committed_bytes; }

size_t volume_capacity(void) {
    // Reserve enough space to replace every sector in one transaction.
    return (size_t)(device->sectors / 2 - 1) * SECTOR_BYTES;
}

static void release(struct allocation *a) {
    kfree(a->references);
    kfree(a->map);
    kfree(a->index);
}

static void adopt(const struct allocation *a) {
    current.references = a->references;
    current.depth = a->depth;
    for (unsigned i = 0; i < a->depth; ++i) current.layers[i] = a->layers[i];
    current.bytes = a->bytes;
    current.map = a->map;
    current.index = a->index;
    current.sectors = a->sectors;
    current.cursor = 1;
}

static size_t metadata_sectors(size_t bytes) {
    size_t count = blocks(bytes), total = count;
    while (count > ROOTS) {
        count = (count + FANOUT - 1) / FANOUT;
        total += count;
    }
    return total;
}

static bool prepare(struct allocation *a, size_t bytes, bool paged) {
    size_t refs = paged ? metadata_sectors(bytes) : 0;
    a->references = kmalloc(refs * sizeof(struct block));
    size_t size = ((size_t)device->sectors + 7) / 8;
    a->map = kmalloc(size);
    a->index = kmalloc(bytes);
    if (!a->map || (bytes && !a->index) || (refs && !a->references)) {
        release(a);
        return false;
    }
    for (size_t i = 0; i < size; ++i) a->map[i] = 0;
    a->bytes = bytes;
    a->depth = 0;
    size_t offset = 0;
    for (size_t count = paged ? blocks(bytes) : 0; count; count = (count + FANOUT - 1) / FANOUT) {
        a->layers[a->depth++] = (struct layer){a->references + offset, count};
        offset += count;
        if (count <= ROOTS) break;
    }
    a->sectors = 0;
    a->cursor = 1;
    return true;
}

static bool marked(const struct allocation *a, uint32_t lba) {
    return a->map[lba / 8] & (1u << (lba % 8));
}

static bool claim(struct allocation *a, uint32_t lba) {
    if (!lba || lba >= device->sectors || lba == device->sectors / 2 ||
        marked(a, lba) || a->sectors >= device->sectors / 2 - 1) return false;
    a->map[lba / 8] |= 1u << (lba % 8);
    ++a->sectors;
    return true;
}

static uint32_t allocate(struct allocation *a) {
    while (a->cursor < device->sectors) {
        uint32_t lba = a->cursor++;
        if (!marked(&current, lba) && claim(a, lba)) return lba;
    }
    return 0;
}

// Number pages from the end. Prepending a directory entry keeps every
// complete page in the unchanged suffix at the same logical position.
static size_t page_span(struct allocation *a, unsigned level, size_t page,
                        unsigned char **data) {
    if (!level) {
        size_t end = a->bytes - page * SECTOR_BYTES;
        size_t size = end < SECTOR_BYTES ? end : SECTOR_BYTES;
        *data = a->index + end - size;
        return size;
    }
    struct layer *children = &a->layers[level - 1];
    size_t start = page * FANOUT;
    size_t count = children->count - start;
    *data = (unsigned char *)(children->refs + start);
    return (count < FANOUT ? count : FANOUT) * sizeof(struct block);
}

static enum result read_pages(struct allocation *a, const struct header *h) {
    size_t roots = a->depth ? a->layers[a->depth - 1].count : 0;
    for (size_t i = roots; i < ROOTS; ++i)
        if (h->roots[i].lba || h->roots[i].checksum) return INVALID;
    for (size_t i = 0; i < roots; ++i)
        a->layers[a->depth - 1].refs[i] = h->roots[i];
    for (unsigned level = a->depth; level-- > 0;) {
        struct layer layer = a->layers[level];
        for (size_t i = 0; i < layer.count; ++i) {
            struct block ref = layer.refs[i];
            unsigned char data[SECTOR_BYTES], *out;
            if (!claim(a, ref.lba)) return INVALID;
            if (!device->read(ref.lba, data)) return IO_ERROR;
            if (crc(data, sizeof data) != ref.checksum) return INVALID;
            size_t size = page_span(a, level, i, &out);
            for (size_t j = 0; j < size; ++j) out[j] = data[j];
            for (size_t j = size; j < sizeof data; ++j)
                if (data[j]) return INVALID;
        }
    }
    return crc(a->index, h->bytes) == h->data_crc ? OK : INVALID;
}

static enum result read_index(struct allocation *a, const struct header *h, uint32_t slot) {
    if (h->magic == MAGIC) return read_pages(a, h);
    bool legacy = h->magic == LEGACY;
    uint32_t lba = legacy ? slot + 1 : h->roots[0].lba;
    size_t offset = 0;
    while (offset < h->bytes) {
        struct index_sector sector;
        if (!claim(a, lba)) return INVALID;
        if (!device->read(lba, &sector)) return IO_ERROR;
        const unsigned char *src = legacy ? (const unsigned char *)&sector : sector.data;
        size_t n = legacy ? SECTOR_BYTES : sizeof sector.data;
        if (n > h->bytes - offset) n = h->bytes - offset;
        for (size_t i = 0; i < n; ++i) a->index[offset++] = src[i];
        lba = legacy ? lba + 1 : sector.next;
    }
    if (!legacy && lba) return INVALID;
    return crc(a->index, h->bytes) == h->data_crc ? OK : INVALID;
}

static enum result read_file(struct allocation *a, struct node *n,
                             const struct block *refs) {
    unsigned char data[SECTOR_BYTES];
    size_t offset = 0;
    while (offset < n->length) {
        if (!claim(a, refs->lba)) return INVALID;
        if (!device->read(refs->lba, data)) return IO_ERROR;
        if (crc(data, sizeof data) != refs->checksum) return INVALID;
        for (size_t i = 0; i < sizeof data && offset < n->length; ++i) {
            if (!data[i]) return INVALID;
            n->data[offset++] = data[i];
        }
        ++refs;
    }
    n->data[offset] = 0;
    return OK;
}

static enum result decode(struct node *root, struct allocation *a, const struct header *h) {
    const unsigned char *p = a->index;
    size_t bytes = h->bytes;
    bool legacy = h->magic == LEGACY;
    struct node *parent = root, *last = NULL;
    unsigned depth = 0;
    while (bytes) {
        if (bytes < sizeof(struct record)) return INVALID;
        const struct record *r = (const void *)p;
        size_t length = r->text ? r->text - 1 : 0;
        size_t size = sizeof *r + r->name +
                      (legacy ? r->text : blocks(length) * sizeof(struct block));
        if (size > bytes || !r->name || r->name > 255) return INVALID;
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
        last = insert_node(parent, name, r->text);
        if (!last) return NO_SPACE;
        last->length = length;
        if (!legacy) {
            last->generation = h->generation;
            last->record_offset = p - a->index;
        }
        if (r->text) {
            const unsigned char *text = s + r->name;
            if (legacy) {
                if (text[length]) return INVALID;
                for (size_t i = 0; i < length; ++i)
                    if (!text[i]) return INVALID;
                copy(last->data, (const char *)text);
            } else {
                enum result result = read_file(a, last, (const void *)text);
                if (result != OK) return result;
            }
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

// Keep sector buffers out of the caller's frame containing both headers.
static __attribute__((noinline)) enum result restore(struct node *root, uint32_t slot,
                                                      const struct header *h) {
    struct allocation a;
    if (!prepare(&a, h->bytes, h->magic == MAGIC)) return NO_SPACE;
    enum result result = read_index(&a, h, slot);
    if (result == OK) result = decode(root, &a, h);
    if (result != OK) {
        discard_tree(root);
        release(&a);
        return result;
    }
    if (h->magic == LEGACY) {
        kfree(a.index);
        a.index = NULL;
    }
    adopt(&a);
    generation = h->generation;
    active = slot;
    committed_bytes = h->magic == LEGACY ? h->bytes : a.sectors * SECTOR_BYTES;
    volume_preferences = (struct preferences){0};
    bool legacy_mode = h->settings.tag == SETTINGS_TAG &&
        h->settings_crc == crc(&h->settings.mode, sizeof h->settings.mode);
    bool with_text = (h->settings.tag & UINT16_MAX) == TEXT_TAG &&
        h->settings_crc == crc(&h->settings, sizeof h->settings);
    if (legacy_mode || with_text) {
        volume_preferences.width = h->settings.mode.width;
        volume_preferences.height = h->settings.mode.height;
        if (with_text) volume_preferences.text_size = h->settings.tag >> 16;
    }
    return OK;
}

enum result volume_load(const struct block_device *disk, struct node *root) {
    if (!disk || disk->sectors < 4 || disk->sectors % 2) return IO_ERROR;
    device = disk;
    bool degraded = false;
    struct header h[2];
    for (unsigned i = 0; i < 2; ++i) {
        if (!disk->read(i * (disk->sectors / 2), &h[i])) {
            log_text("volume header read error\n");
            h[i].generation = 0;
            degraded = true;
            continue;
        }
        if ((h[i].magic != MAGIC && h[i].magic != CHAIN && h[i].magic != LEGACY) ||
            h[i].bytes > volume_capacity() || h[i].header_crc != header_crc(&h[i])) {
            if (h[i].generation) log_text("invalid volume header\n");
            h[i].generation = 0;
        }
    }
    unsigned newest = h[1].generation > h[0].generation;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned index = newest ^ i;
        if (!h[index].generation) continue;
        enum result result = restore(root, index * (disk->sectors / 2), &h[index]);
        if (result == IO_ERROR) {
            log_text("volume generation read error\n");
            degraded = true;
            continue;
        }
        if (result == OK && degraded) return READ_ONLY;
        if (result != INVALID) return result;
        log_text("invalid volume generation\n");
    }
    return degraded ? IO_ERROR : INVALID;
}

static struct node *next_node(struct node *root, struct node *n, uint32_t *depth) {
    if (n->first) {
        ++*depth;
        return n->first;
    }
    while (!n->next) {
        n = n->parent;
        if (n == root) return NULL;
        --*depth;
    }
    return n->next;
}

static size_t name_length(const struct node *n) {
    size_t length = 0;
    while (n->name[length]) ++length;
    return length;
}

static bool measure(struct node *root, uint32_t *bytes) {
    size_t size = 0, sectors = 0;
    uint32_t depth = 0;
    for (struct node *n = root->first; n; n = next_node(root, n, &depth)) {
        size_t count = blocks(n->length);
        size += sizeof(struct record) + name_length(n) + count * sizeof(struct block);
        sectors += count;
    }
    sectors += metadata_sectors(size);
    if (size > UINT32_MAX || sectors > device->sectors / 2 - 1) return false;
    *bytes = size;
    return true;
}

static bool write_checked(uint32_t lba, const void *data) {
    unsigned char check[SECTOR_BYTES];
    return device->write(lba, data) && device->read(lba, check) &&
           same(data, check, SECTOR_BYTES);
}

static bool write_file(struct allocation *a, struct node *n, struct block *refs) {
    const struct block *old = NULL;
    size_t old_length = 0;
    // A subtree moved out to /tmp may still have offsets from an older index.
    if (n->generation == generation) {
        const struct record *r = (const void *)(current.index + n->record_offset);
        old = (const void *)(current.index + n->record_offset + sizeof *r + r->name);
        old_length = r->text - 1;
    }
    for (size_t offset = 0; offset < n->length; offset += SECTOR_BYTES) {
        size_t count = n->length - offset;
        if (count > SECTOR_BYTES) count = SECTOR_BYTES;
        size_t i = offset / SECTOR_BYTES;
        if (offset + count <= old_length &&
            (count == SECTOR_BYTES || n->length == old_length) &&
            (!n->previous || same(n->previous + offset, n->data + offset, count))) {
            refs[i] = old[i];
            if (!claim(a, refs[i].lba)) return false;
            continue;
        }
        unsigned char sector[SECTOR_BYTES];
        for (size_t j = 0; j < count; ++j) sector[j] = n->data[offset + j];
        for (size_t j = count; j < SECTOR_BYTES; ++j) sector[j] = 0;
        refs[i].lba = allocate(a);
        refs[i].checksum = crc(sector, sizeof sector);
        if (!refs[i].lba || !write_checked(refs[i].lba, sector)) return false;
    }
    return true;
}

static bool encode(struct node *root, struct allocation *a) {
    uint32_t depth = 0;
    unsigned char *p = a->index;
    for (struct node *n = root->first; n; n = next_node(root, n, &depth)) {
        struct record *r = (void *)p;
        r->depth = depth;
        r->name = name_length(n);
        r->text = n->data ? n->length + 1 : 0;
        p += sizeof *r;
        for (size_t i = 0; i < r->name; ++i) *p++ = n->name[i];
        if (n->length && !write_file(a, n, (void *)p)) return false;
        p += blocks(n->length) * sizeof(struct block);
    }
    return true;
}

static bool write_index(struct allocation *a, struct header *h) {
    // Build leaves first, then copy only ancestors whose child addresses changed.
    for (unsigned level = 0; level < a->depth; ++level) {
        struct layer layer = a->layers[level];
        for (size_t i = 0; i < layer.count; ++i) {
            unsigned char *src, *prior;
            size_t size = page_span(a, level, i, &src);
            if (level < current.depth && i < current.layers[level].count &&
                page_span(&current, level, i, &prior) == size && same(src, prior, size)) {
                layer.refs[i] = current.layers[level].refs[i];
                if (!claim(a, layer.refs[i].lba)) return false;
                continue;
            }
            unsigned char data[SECTOR_BYTES];
            for (size_t j = 0; j < size; ++j) data[j] = src[j];
            for (size_t j = size; j < sizeof data; ++j) data[j] = 0;
            uint32_t lba = allocate(a);
            if (!lba || !write_checked(lba, data)) return false;
            layer.refs[i] = (struct block){lba, crc(data, sizeof data)};
        }
    }
    size_t roots = a->depth ? a->layers[a->depth - 1].count : 0;
    for (size_t i = 0; i < ROOTS; ++i)
        h->roots[i] = i < roots ? a->layers[a->depth - 1].refs[i] : (struct block){0};
    return true;
}

static void publish(struct node *root, struct allocation *a, uint32_t slot) {
    release(&current);
    adopt(a);
    active = slot;
    ++generation;
    committed_bytes = a->sectors * SECTOR_BYTES;
    uint32_t depth = 0;
    size_t offset = 0;
    for (struct node *n = root->first; n; n = next_node(root, n, &depth)) {
        const struct record *r = (const void *)(a->index + offset);
        n->generation = generation;
        n->record_offset = offset;
        offset += sizeof *r + r->name + blocks(n->length) * sizeof(struct block);
    }
}

enum result volume_save(struct node *root) {
    struct header h;
    if (generation == UINT64_MAX || !measure(root, &h.bytes)) return NO_SPACE;
    struct allocation a;
    if (!prepare(&a, h.bytes, true)) return NO_SPACE;
    if (!encode(root, &a) || !write_index(&a, &h) || !device->flush()) {
        release(&a);
        return IO_ERROR;
    }

    h.magic = MAGIC;
    h.generation = generation + 1;
    h.data_crc = crc(a.index, h.bytes);
    h.header_crc = header_crc(&h);
    h.settings.tag = h.settings_crc = 0;
    h.settings.mode.width = volume_preferences.width;
    h.settings.mode.height = volume_preferences.height;
    if (volume_preferences.text_size) {
        h.settings.tag = TEXT_TAG | ((uint32_t)volume_preferences.text_size << 16);
        h.settings_crc = crc(&h.settings, sizeof h.settings);
    } else if (volume_preferences.width) {
        h.settings.tag = SETTINGS_TAG;
        h.settings_crc = crc(&h.settings.mode, sizeof h.settings.mode);
    }
    uint32_t slot = active ? 0 : device->sectors / 2;
    if (!write_checked(slot, &h) || !device->flush()) {
        release(&a);
        return IO_ERROR;
    }
    publish(root, &a, slot);
    return OK;
}
