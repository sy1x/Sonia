#pragma once
#include "block.h"
#include "fs.h"

struct node {
    struct node *parent, *next, *first;
    char *data;
    char name[256];
    size_t length, references;
    uint64_t generation;
    size_t record_offset;
    const char *previous; // Valid only while committing a replacement buffer.
    bool tool;
};

struct node *child(struct node *parent, const char *name);
struct node *insert_node(struct node *parent, const char *name, size_t bytes);
size_t volume_capacity(void);
size_t volume_used(void);
void restore_order(struct node *parent);
void discard_tree(struct node *root);
enum result volume_load(const struct block_device *disk, struct node *root);
enum result volume_save(struct node *root);
extern struct preferences volume_preferences;
