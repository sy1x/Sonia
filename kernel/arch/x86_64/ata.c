#include "block.h"
#include "io.h"
#include <stddef.h>

// Secondary IDE master only. The primary channel holds the boot image.
enum { DATA = 0x170, COUNT = 0x172, LOW, MID, HIGH, DRIVE, STATUS,
       CONTROL = 0x376, BUSY = 128, FAULT = 32, DRQ = 8, ERROR = 1 };

static struct block_device disk;

enum phase { SELECT, TRANSFER, COMPLETE };

static bool ready(enum phase phase) {
    for (unsigned i = 0; i < 4; ++i) in8(CONTROL);
    for (unsigned i = 0; i < 1000000; ++i) {
        uint8_t status = in8(STATUS);
        if (!status || status == 255) return false;
        if (status & BUSY) continue;
        // ERR from the previous command can persist until the next command.
        if ((status & FAULT) || (phase != SELECT && (status & ERROR))) return false;
        if (!!(status & DRQ) == (phase == TRANSFER)) return true;
    }
    return false;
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
    if (!select_sector(lba, 0x20)) return false;
    receive(buffer);
    return ready(COMPLETE);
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
    out8(CONTROL, 2);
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
