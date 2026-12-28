#pragma once
#include <stddef.h>
#include <stdint.h>

#define PAGE_SIZE 4096
void pages_add(void *base, size_t bytes);
void *page_alloc(void);
void page_free(void *page);
size_t pages_free(void);
