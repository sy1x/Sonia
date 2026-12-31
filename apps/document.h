#pragma once
#include "ui.h"

struct step;

struct document {
    char text[SONIA_TEXT_MAX + 1];
    char query[LIMIT];
    size_t size, pos, top, left, goal, match;
    size_t used, total, saved, capacity, offset;
    struct document *next;
};

struct document_mode {
    struct document *(*active)(void);
    bool (*open)(const char *source, size_t bytes);
    const char *(*pack)(char *buffer);
    bool (*dirty)(void);
    void (*mark_saved)(void);
    bool (*handle_key)(int key);
    const char *(*tab_name)(void);
    void (*run)(void);
};

int edit_document(const char *title, const struct document_mode *mode);
void document_reset(struct document *doc, const char *source, size_t bytes);
void document_draw(struct document *doc, const char *title, const char *path,
                   const char *tab, bool dirty, const char *help);
void document_key(struct document *doc, int key);
void document_message(const char *text);
