#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The volume stores the text length including its terminator in 16 bits.
#define FS_TEXT_MAX (UINT16_MAX - 1u)

struct preferences {
    uint16_t width, height, text_size;
};

struct node;
enum result { OK, MISSING, EXISTS, READ_ONLY, INVALID, NOT_DIR, IS_DIR, BUSY, NO_SPACE, IO_ERROR };

struct node *fs_root(void);
struct node *fs_find(struct node *cwd, const char *path);
struct node *fs_parent(struct node *node);
struct node *fs_first(struct node *dir);
struct node *fs_next(struct node *node);
const char *fs_name(struct node *node);
bool fs_directory(struct node *node);
struct block_device;
struct file;
enum result fs_mount(const struct block_device *disk);
enum result fs_open(struct node *cwd, const char *path, bool writable, struct file **file);
size_t fs_read(struct file *file, char *buffer, size_t bytes);
enum result fs_seek(struct file *file, size_t offset);
enum result fs_write(struct file *file, const char *text);
void fs_close(struct file *file);
enum result fs_create(struct node *cwd, const char *path, const char *text);
struct file_info {
    size_t size, capacity, free_bytes;
    bool read_only;
};

struct file_info fs_info(struct node *node);
enum result fs_copy(struct node *cwd, const char *from, const char *to);
enum result fs_move(struct node *cwd, const char *from, const char *to);
enum result fs_remove(struct node *cwd, const char *path);
bool fs_publish(const char *name, void *data, size_t size, bool tool);
const unsigned char *fs_image(struct node *node, size_t *size);
enum result fs_replace_open(struct node *cwd, const char *path, struct file **out);
bool fs_program(struct node *node);
bool fs_tool(struct node *node);
struct preferences fs_preferences(void);
enum result fs_set_preferences(struct preferences value);
