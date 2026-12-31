#include "process.h"
#include "machine.h"
#include "io.h"

struct table {
    uint16_t limit;
    uintptr_t base;
} __attribute__((packed));

struct gate {
    uint16_t low, selector;
    uint8_t ist, flags;
    uint16_t middle;
    uint32_t high, reserved;
};

struct task_state {
    uint32_t reserved;
    uint64_t rsp[3], pad, ist[7], pad2;
    uint16_t pad3, iomap;
} __attribute__((packed));

static struct task_state tss;
extern char emergency_top[], fault_top[];
static uint64_t gdt[7] = {
    0, 0x00af9a000000ffff, 0x00cf92000000ffff, 0, 0,
    0x00cff2000000ffff, 0x00affa000000ffff
};
static struct gate idt[256];
extern uintptr_t traps[32];
extern void syscall_gate(void);
extern void keyboard_irq(void), spurious_irq(void);
extern void timer_irq(void);
extern void load_tables(struct table *, struct table *);

static void install(unsigned n, uintptr_t address) {
    idt[n] = (struct gate){address, 8, n == 8 ? 1 : n == 14 ? 2 : 0, 0x8e, address >> 16, address >> 32, 0};
}

void exceptions_init(void) {
    tss.ist[0] = (uintptr_t)emergency_top;
    tss.ist[1] = (uintptr_t)fault_top;
    tss.iomap = sizeof tss;
    uintptr_t p = (uintptr_t)&tss;
    gdt[3] = (sizeof tss - 1) | ((p & 0xffffff) << 16) |
             (0x89ull << 40) | ((p & 0xff000000) << 32);
    gdt[4] = p >> 32;
    for (unsigned i = 0; i < 32; ++i) install(i, traps[i]);
    install(128, (uintptr_t)syscall_gate);
    idt[128].flags = 0xee;
    install(33, (uintptr_t)keyboard_irq);
    install(32, (uintptr_t)timer_irq);
    install(39, (uintptr_t)spurious_irq);
    struct table gdtr = {sizeof gdt - 1, (uintptr_t)gdt};
    struct table idtr = {sizeof idt - 1, (uintptr_t)idt};
    load_tables(&gdtr, &idtr);
}

void set_kernel_stack(uintptr_t stack) {
    tss.rsp[0] = stack;
}

_Noreturn void exception(const uint64_t *frame, uint64_t cr2) {
    log_text("exception ");
    log_hex(frame[0]);
    log_text(" error ");
    log_hex(frame[1]);
    log_text(" rip ");
    log_hex(frame[2]);
    if (frame[0] == 14) {
        log_text(" cr2 ");
        log_hex(cr2);
    }
    log_text("\n");
    if ((frame[3] & 3) == 3 && frame[0] != 2 && frame[0] != 8 && frame[0] != 18)
        user_leave(-1);
    panic("cpu fault");
}
