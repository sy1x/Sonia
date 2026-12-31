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
    enum result mount = fs_mount(storage_probe());
    if (mount != OK) {
        log_text(mount == READ_ONLY ? "volume read error, recovered files\n" : "user volume unavailable\n");
        output("/user read only\n");
    } else {
        struct preferences saved = fs_preferences();
        if (saved.width && !console_resize(saved.width, saved.height))
            log_text("saved display unavailable\n");
        if (saved.text_size && !console_set_text_size(saved.text_size))
            log_text("saved text size unavailable\n");
    }
#ifdef TEST_STORAGE
    extern void storage_test(void);
    storage_test();
#endif
    shell();
}
