#include "io.h"
#include "machine.h"

enum { COM = 0x3f8 };

void serial_init(void) {
    out8(COM + 1, 0);
    out8(COM + 3, 0x80);
    out8(COM, 1);
    out8(COM + 1, 0);
    out8(COM + 3, 3);
    out8(COM + 2, 7);
    out8(COM + 4, 3);
}

static void send(char ch) {
    for (unsigned i = 0; i < 10000; ++i) {
        if (in8(COM + 5) & 32) {
            out8(COM, ch);
            return;
        }
    }
}

void log_text(const char *text) {
    while (*text) {
        if (*text == '\n') send('\r');
        send(*text++);
    }
}

void log_hex(uint64_t n) {
    log_text("0x");
    for (int i = 60; i >= 0; i -= 4) send("0123456789abcdef"[(n >> i) & 15]);
}

_Noreturn void panic(const char *message) {
    log_text("panic: ");
    log_text(message);
    log_text("\n");
    for (;;) __asm__ volatile("cli; hlt");
}
