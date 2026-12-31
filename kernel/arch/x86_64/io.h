#pragma once
#include <stdint.h>

static inline void out8(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" :: "a"(value), "Nd"(port));
}

static inline void out16(uint16_t port, uint16_t value) {
    __asm__ volatile("outw %0, %1" :: "a"(value), "Nd"(port));
}

static inline uint8_t in8(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint32_t pci_bus0_read32(unsigned slot, unsigned function, unsigned offset) {
    uint32_t address = 0x80000000u | (slot << 11) | (function << 8) | offset;
    uint32_t value;
    __asm__ volatile("outl %0, %1" :: "a"(address), "d"((uint16_t)0xcf8));
    __asm__ volatile("inl %1, %0" : "=a"(value) : "d"((uint16_t)0xcfc));
    return value;
}
