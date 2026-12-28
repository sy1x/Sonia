#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void vm_begin(uintptr_t direct_base, uintptr_t image_phys, uintptr_t image_virt);
void vm_add_ram(uintptr_t physical, size_t length);
void vm_activate(uintptr_t framebuffer, size_t bytes);

uintptr_t vm_heap_base(void);
size_t vm_heap_capacity(void);
bool vm_commit(uintptr_t start, size_t bytes);
void vm_release(uintptr_t start, size_t bytes);
void vm_module(uintptr_t address, size_t length);
