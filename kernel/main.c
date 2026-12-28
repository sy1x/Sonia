#include "block.h"
#include "fs.h"
#include "console.h"
#include "machine.h"
#include "pages.h"

_Noreturn void kernel_main(struct display screen) {
    if (!pages_free()) panic("no usable memory");
    log_text("free pages ");
    log_hex(pages_free());
    log_text("\n");
#ifdef TEST_CASE
    extern _Noreturn void memory_test(void);
    memory_test();
#endif
    console_init(screen);
    keyboard_init();
    if (fs_mount(storage_probe()) != OK) {
        log_text("user volume unavailable\n");
        output("/user read only\n");
    }
#ifdef TEST_STORAGE
    extern void storage_test(void);
    storage_test();
#endif
    shell();
}
