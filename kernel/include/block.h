#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { SECTOR_BYTES = 512 };
struct block_device {
    uint32_t sectors;
    bool (*read)(uint32_t lba, void *buffer);
    bool (*write)(uint32_t lba, const void *buffer);
    bool (*flush)(void);
};

const struct block_device *storage_probe(void);
