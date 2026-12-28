#pragma once
#include <stddef.h>

void *kmalloc(size_t bytes);
void kfree(void *pointer);
