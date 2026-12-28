#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct node;
enum launch_result { LAUNCHED, BAD_IMAGE, NO_MEMORY, USER_FAULT, INTERRUPTED, REPLACE_PROCESS };
enum launch_result launch(struct node *cwd, struct node *program, const char *argument, unsigned *status);

#define USER_TOP 0x0000800000000000ull
#define USER_STACK (USER_TOP - 4096)
#define STACK_BYTES (64 * 1024)
#define HEAP_BASE 0x0000400000000000ull
#define HEAP_END (USER_STACK - STACK_BYTES - 4096)

bool user_begin(void);
void user_end(void);
void *user_page(uintptr_t address, bool write, bool execute);
void user_release(uintptr_t address);
bool user_buffer(uintptr_t address, size_t length, bool write);
enum launch_result elf_load(const unsigned char *data, size_t size, uintptr_t *entry);

int user_enter(uintptr_t entry, uintptr_t stack);
_Noreturn void user_leave(int status);
long system_call(uint64_t number, uintptr_t a, uintptr_t b, uintptr_t c);
extern volatile bool process_active, process_cancel;
const char *launch_path(void);
