#pragma once
#include <stdint.h>

void serial_init(void);
void log_text(const char *text);
void log_hex(uint64_t number);
_Noreturn void panic(const char *message);
void exceptions_init(void);
void machine_shutdown(void);
_Noreturn void machine_restart(void);
void keyboard_init(void);
int keyboard_read(void);
int keyboard_read_timed(void);
