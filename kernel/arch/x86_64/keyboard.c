#include "process.h"
#include "console.h"
#include "machine.h"
#include "io.h"
#include <sonia/abi.h>

static void wait_ready(unsigned mask, unsigned value) {
    for (unsigned i = 0; i < 100000; ++i)
        if ((in8(0x64) & mask) == value) return;
    panic("keyboard timeout");
}

static void command(uint8_t byte) {
    wait_ready(2, 0);
    out8(0x64, byte);
}

static void write_data(uint8_t byte) {
    wait_ready(2, 0);
    out8(0x60, byte);
}

void keyboard_init(void) {
    // Remap both 8259s and expose the timer and keyboard.
    out8(0x20, 0x11);
    out8(0xa0, 0x11);
    out8(0x21, 32);
    out8(0xa1, 40);
    out8(0x21, 4);
    out8(0xa1, 2);
    out8(0x21, 1);
    out8(0xa1, 1);
    out8(0x21, 0xfc);
    out8(0xa1, 0xff);
    // PIT channel 0 at 100 Hz.
    out8(0x43, 0x36);
    out8(0x40, 11932 & 255);
    out8(0x40, 11932 >> 8);

    command(0xad);
    command(0xa7);
    for (unsigned i = 0; i < 256 && (in8(0x64) & 1); ++i) in8(0x60);
    command(0x20);
    wait_ready(1, 1);
    uint8_t config = in8(0x60);
    command(0x60);
    write_data((config | 0x41) & ~0x12);
    command(0xae);
    write_data(0xf4);
    wait_ready(1, 1);
    if (in8(0x60) != 0xfa) panic("keyboard enable");
    __asm__ volatile("sti" ::: "memory");
}

static int decode(uint8_t code) {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    static bool extended, caps, shift_tap;
    static unsigned shift, ctrl;
    if (code == 0xe0) {
        extended = true;
        return 0;
    }
    bool ext = extended;
    extended = false;
    unsigned key = code & 127;
    bool down = code < 128;
    if (key == 29) {
        unsigned mask = ext ? 2 : 1;
        ctrl = down ? ctrl | mask : ctrl & ~mask;
        shift_tap = false;
        return 0;
    }
    if (!ext && (key == 42 || key == 54)) {
        unsigned mask = key == 42 ? 1 : 2;
        if (down && !(shift & mask)) shift_tap = !shift && !ctrl;
        bool tapped = !down && shift == mask && shift_tap;
        shift = down ? shift | mask : shift & ~mask;
        if (!shift) shift_tap = false;
        return tapped && process_active ? SONIA_SHIFT_TAP : 0;
    }
    if (!down) return 0;
    shift_tap = false;
    if (ext) {
        switch (key) {
        case 28: return '\n';
        case 71: return HOME;
        case 72: return UP;
        case 75: return LEFT;
        case 77: return RIGHT;
        case 79: return END;
        case 80: return DOWN;
        case 83: return DELETE_KEY;
        default: return 0;
        }
    }
    if (key == 58) caps = !caps;
    if (key >= sizeof plain - 1) return 0;
    int c = plain[key];
    if (c == '\t' && shift) return BACK_TAB;
    if (c >= 'a' && c <= 'z') {
        if (ctrl) return c - 'a' + 1;
        if (caps) return shift ? c : upper[key];
    }
    return shift ? upper[key] : c;
}

enum { QUEUE_SIZE = 128 };
static volatile int queue[QUEUE_SIZE];
static volatile unsigned head, tail;
static volatile bool overflow;
volatile uint64_t timer_ticks;

void keyboard_interrupt(uint64_t cs) {
    while (in8(0x64) & 1) {
        int key = decode(in8(0x60));
        if (!key) continue;
        if (key == 3 && process_active) {
            process_cancel = true;
            continue;
        }
        unsigned next = (head + 1) % QUEUE_SIZE;
        if (next == tail) overflow = true;
        else {
            queue[head] = key;
            head = next;
        }
    }
    out8(0x20, 0x20);
    if ((cs & 3) && process_cancel) user_leave(-2);
}

static int read_key(bool timed) {
    __asm__ volatile("cli" ::: "memory");
    uint64_t deadline = timer_ticks + 50;
    while (head == tail && !overflow && !process_cancel &&
           (!timed || timer_ticks < deadline))
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    int key;
    if (process_cancel) key = 3;
    else if (overflow) {
        overflow = false;
        tail = head;
        key = INPUT_OVERFLOW;
    } else if (head != tail) {
        key = queue[tail];
        tail = (tail + 1) % QUEUE_SIZE;
    } else key = 0;
    __asm__ volatile("sti" ::: "memory");
    return key;
}

int keyboard_read(void) { return read_key(false); }
int keyboard_read_timed(void) { return read_key(true); }

#ifdef TEST_STORAGE
void wait_for_input_batch(void) {
    log_text("overflow test\n");
    while (!overflow) __asm__ volatile("pause");
    if (keyboard_read() != INPUT_OVERFLOW) panic("queue overflow");
    log_text("queue ready\n");
    while ((head + QUEUE_SIZE - tail) % QUEUE_SIZE < 4)
        __asm__ volatile("pause");
}
#endif
