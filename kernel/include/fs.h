#pragma once
#include <stdbool.h>
#include <stddef.h>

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
enum result fs_move(struct node *cwd, const char *from, const char *to);
enum result fs_remove(struct node *cwd, const char *path);
bool fs_publish(const char *name, void *data, size_t size);
const unsigned char *fs_image(struct node *node, size_t *size);
enum result fs_replace_open(struct node *cwd, const char *path, struct file **out);
bool fs_program(struct node *node);
