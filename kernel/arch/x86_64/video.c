#include "video.h"
#include "machine.h"

// QEMU standard VGA exposes the Bochs display interface on 0x1ce/0x1cf.
enum { ID, XRES, YRES, BPP, ENABLE, BANK, VIRTUAL_WIDTH, VIRTUAL_HEIGHT,
       X_OFFSET, Y_OFFSET, MEMORY_64K };
enum { LINEAR = 0x41, GET_CAPS = 2 };

static size_t aperture;

static void write16(uint16_t port, uint16_t value) {
    __asm__ volatile("outw %0, %1" :: "a"(value), "Nd"(port));
}

static uint16_t reg(unsigned index) {
    uint16_t value;
    write16(0x1ce, index);
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"((uint16_t)0x1cf));
    return value;
}

static void set(unsigned index, uint16_t value) {
    write16(0x1ce, index);
    write16(0x1cf, value);
}

static uint32_t pci(unsigned slot, unsigned offset) {
    uint32_t value;
    uint32_t address = 0x80000000u | (slot << 11) | offset;
    __asm__ volatile("outl %0, %1" :: "a"(address), "d"((uint16_t)0xcf8));
    __asm__ volatile("inl %1, %0" : "=a"(value) : "d"((uint16_t)0xcfc));
    return value;
}

size_t video_probe(uintptr_t physical, size_t visible) {
    // Extend the mapping only for a matching bus-0 framebuffer BAR.
    for (unsigned slot = 0; slot < 32; ++slot) {
        if (pci(slot, 0) != 0x11111234u) continue;
        uint32_t bar = pci(slot, 0x10);
        if ((bar & 7) || (bar & ~15u) != physical) continue;
        uint16_t id = reg(ID);
        if (id < 0xb0c0 || id > 0xb0c5 || reg(BPP) != 32) continue;
        size_t bytes = (size_t)reg(MEMORY_64K) << 16;
        if (bytes < visible || bytes > 0x100000000ull - physical) continue;
        aperture = bytes;
        return bytes;
    }
    return visible;
}

static bool program(unsigned width, unsigned height, unsigned stride) {
    set(ENABLE, 0);
    set(XRES, width);
    set(YRES, height);
    set(BPP, 32);
    set(VIRTUAL_WIDTH, stride);
    set(X_OFFSET, 0);
    set(Y_OFFSET, 0);
    set(ENABLE, LINEAR);
    return reg(XRES) == width && reg(YRES) == height && reg(BPP) == 32 &&
           reg(VIRTUAL_WIDTH) == stride && reg(VIRTUAL_HEIGHT) >= height;
}

bool video_mode(unsigned width, unsigned height) {
    if (!aperture || width % 8 || width < 640 || height < 400 ||
        width > UINT16_MAX || height > UINT16_MAX || width * (size_t)height > aperture / 4)
        return false;
    unsigned flags = reg(ENABLE);
    set(ENABLE, flags | GET_CAPS);
    unsigned max_width = reg(XRES), max_height = reg(YRES);
    set(ENABLE, flags);
    if (width > max_width || height > max_height) return false;
    unsigned old_width = reg(XRES), old_height = reg(YRES), old_stride = reg(VIRTUAL_WIDTH);
    if (program(width, height, width)) return true;
    if (!program(old_width, old_height, old_stride)) panic("display restore");
    return false;
}
