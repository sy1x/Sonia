#include "machine.h"
#include "io.h"

static uint32_t piix4_pm_config(uint8_t offset) {
    // QEMU's PC machine puts the PIIX4 power management function at 00:01.3.
    return pci_bus0_read32(1, 3, offset);
}

static _Noreturn void wait_for_power_event(void) {
    __asm__ volatile("cli" ::: "memory");
    for (;;) __asm__ volatile("hlt");
}

void machine_shutdown(void) {
    if (piix4_pm_config(0) != 0x71138086u || !(piix4_pm_config(0x80) & 1))
        return;
    uint16_t base = piix4_pm_config(0x40) & 0xffc0;
    if (!base) return;

    // PM1 control is at base + 4. QEMU uses sleep type 0 for soft power-off.
    out16(base + 4, 1u << 13);
    wait_for_power_event();
}

_Noreturn void machine_restart(void) {
    // Request a system reset through the PC chipset's reset control port.
    out8(0xcf9, 0x06);
    wait_for_power_event();
}
