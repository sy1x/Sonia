#include "block.h"
#include "io.h"
#include "machine.h"
#include <stddef.h>

// Secondary IDE master only. The primary channel holds the boot image.
enum { DATA = 0x170, COUNT = 0x172, LOW, MID, HIGH, DRIVE, STATUS,
       CONTROL = 0x376, NIEN = 2, SRST = 4, BUSY = 128, FAULT = 32, DRQ = 8, ERROR = 1 };

static struct block_device disk;

enum phase { SELECT, TRANSFER, COMPLETE };

// PIT channel 2 is reserved for polling deadlines. Keep its speaker off.
enum { PIT_COUNTER = 0x42, PIT_COMMAND = 0x43, SPEAKER = 0x61, PIT_HZ = 1193182 };

static void clock_start(void) {
    uint8_t speaker = in8(SPEAKER) & ~3u;
    out8(SPEAKER, speaker);
    out8(PIT_COMMAND, 0xb4); // Channel 2, low/high bytes, rate generator.
    out8(PIT_COUNTER, 0);
    out8(PIT_COUNTER, 0);    // Reload after 65536 ticks.
    out8(SPEAKER, speaker | 1);
}

static uint16_t clock_count(void) {
    out8(PIT_COMMAND, 0x80); // Latch channel 2.
    uint16_t low = in8(PIT_COUNTER);
    return low | ((uint16_t)in8(PIT_COUNTER) << 8);
}

static unsigned ticks_since(uint16_t *last) {
    uint16_t now = clock_count();
    uint16_t elapsed = *last - now;
    *last = now;
    return elapsed;
}

static void delay(unsigned ticks) {
    uint16_t last = clock_count();
    unsigned elapsed = 0;
    while (elapsed < ticks) elapsed += ticks_since(&last);
}

static bool ready(enum phase phase) {
    for (unsigned i = 0; i < 4; ++i) in8(CONTROL);
    uint16_t last = clock_count();
    unsigned elapsed = 0;
    do {
        uint8_t status = in8(CONTROL);
        if (!status || status == 255) return false;
        if (!(status & BUSY)) {
            // ERR from the previous command can persist until the next command.
            if ((status & FAULT) || (phase != SELECT && (status & ERROR))) return false;
            if (!!(status & DRQ) == (phase == TRANSFER)) return true;
        }
        elapsed += ticks_since(&last);
    } while (elapsed < 5 * PIT_HZ);
    log_text("ATA command timed out\n");
    return false;
}

static void reset_channel(void) {
    // Abort any command still in progress before trying the other generation.
    out8(CONTROL, NIEN | SRST);
    delay(12); // Hold SRST for at least 5 microseconds.
    out8(CONTROL, NIEN);
    delay(2400); // Wait at least 2 milliseconds before selecting the device.
    (void)ready(SELECT);
}

static void receive(void *buffer) {
    size_t words = SECTOR_BYTES / 2;
    __asm__ volatile("rep insw" : "+D"(buffer), "+c"(words) : "d"((uint16_t)DATA) : "memory");
}

static bool select_sector(uint32_t lba, uint8_t opcode) {
    if (lba >= disk.sectors || lba >= (1u << 28)) return false;
    out8(DRIVE, 0xe0 | (lba >> 24));
    if (!ready(SELECT)) return false;
    out8(COUNT, 1);
    out8(LOW, lba);
    out8(MID, lba >> 8);
    out8(HIGH, lba >> 16);
    out8(STATUS, opcode);
    return ready(TRANSFER);
}

static bool read_sector(uint32_t lba, void *buffer) {
    if (select_sector(lba, 0x20)) {
        receive(buffer);
        if (ready(COMPLETE)) return true;
    }
    reset_channel();
    return false;
}

static bool write_sector(uint32_t lba, const void *buffer) {
    if (!select_sector(lba, 0x30)) return false;
    size_t words = SECTOR_BYTES / 2;
    __asm__ volatile("rep outsw" : "+S"(buffer), "+c"(words) : "d"((uint16_t)DATA) : "memory");
    return ready(COMPLETE);
}

static bool flush(void) {
    out8(STATUS, 0xe7);
    return ready(COMPLETE);
}

const struct block_device *storage_probe(void) {
    clock_start();
    out8(CONTROL, NIEN);
    out8(DRIVE, 0xa0);
    for (unsigned i = 0; i < 4; ++i) in8(CONTROL);
    out8(COUNT, 0);
    out8(LOW, 0);
    out8(MID, 0);
    out8(HIGH, 0);
    out8(STATUS, 0xec);
    if (!ready(TRANSFER)) return NULL;
    uint16_t id[256];
    receive(id);
    if (!ready(COMPLETE) || !(id[49] & 512)) return NULL;
    static const char serial[] = "SONIA-USER          ";
    for (unsigned i = 0; i < 20; ++i)
        if (((id[10 + i / 2] >> (i % 2 ? 0 : 8)) & 255) != serial[i]) return NULL;
    disk = (struct block_device){id[60] | ((uint32_t)id[61] << 16),
                                 read_sector, write_sector, flush};
    return &disk;
}
