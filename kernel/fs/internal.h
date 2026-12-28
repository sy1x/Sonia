#pragma once
#include "block.h"
#include "fs.h"

struct node {
    struct node *parent, *next, *first;
    char *data;
    char name[256];
    size_t length, references;
};

struct node *child(struct node *parent, const char *name);
struct node *insert_node(struct node *parent, const char *name, bool file);
void discard_tree(struct node *root);
enum result volume_load(const struct block_device *disk, struct node *root);
enum result volume_save(struct node *root);
