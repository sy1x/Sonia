#include "video.h"
#include "fs.h"
#include "vm.h"
#include <limine.h>
#include "console.h"
#include "machine.h"
#include "pages.h"

#define REQUEST(section_name) __attribute__((used, section(section_name))) static volatile
REQUEST(".requests.start") LIMINE_REQUESTS_START_MARKER
REQUEST(".requests") LIMINE_BASE_REVISION(3)
REQUEST(".requests") struct limine_framebuffer_request video = {.id = LIMINE_FRAMEBUFFER_REQUEST};
REQUEST(".requests") struct limine_memmap_request memory = {.id = LIMINE_MEMMAP_REQUEST};
REQUEST(".requests") struct limine_hhdm_request direct = {.id = LIMINE_HHDM_REQUEST};
REQUEST(".requests") struct limine_kernel_address_request image = {.id = LIMINE_KERNEL_ADDRESS_REQUEST};
REQUEST(".requests") struct limine_module_request modules = {.id = LIMINE_MODULE_REQUEST};
REQUEST(".requests.end") LIMINE_REQUESTS_END_MARKER

static struct display display_info(void) {
    if (!video.response || !video.response->framebuffer_count) panic("no display");
    struct limine_framebuffer *f = video.response->framebuffers[0];
    if (f->memory_model != LIMINE_FRAMEBUFFER_RGB || f->bpp != 32 ||
        f->pitch % 4 || f->pitch / 4 < f->width ||
        f->red_mask_size != 8 || f->green_mask_size != 8 || f->blue_mask_size != 8 ||
        f->red_mask_shift > 24 || f->green_mask_shift > 24 || f->blue_mask_shift > 24)
        panic("display format");
    return (struct display){f->address, f->width, f->height, f->pitch / 4,
        (255u << f->red_mask_shift) | (255u << f->green_mask_shift) |
        (255u << f->blue_mask_shift)};
}

_Noreturn void kernel_main(struct display screen);

_Noreturn void boot(void) {
    serial_init();
    exceptions_init();
    if (!LIMINE_BASE_REVISION_SUPPORTED || !memory.response || !direct.response || !image.response)
        panic("boot protocol");
    for (size_t i = 0; i < memory.response->entry_count; ++i) {
        struct limine_memmap_entry *e = memory.response->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE)
            pages_add((void *)(direct.response->offset + e->base), e->length);
    }
    struct display screen = display_info();
    vm_begin(direct.response->offset, image.response->physical_base, image.response->virtual_base);
    for (size_t i = 0; i < memory.response->entry_count; ++i) {
        struct limine_memmap_entry *e = memory.response->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE) vm_add_ram(e->base, e->length);
    }
    if (!screen.stride || screen.height > SIZE_MAX / 4 / screen.stride)
        panic("framebuffer size");
    // Only the module bytes survive the switch. Copy names out of loader memory.
    struct module {
        struct module *next;
        void *data;
        size_t size;
        bool tool;
        char name[256];
    } *list = NULL;
    if (modules.response) {
        for (size_t i = 0; i < modules.response->module_count; ++i) {
            struct limine_file *file = modules.response->modules[i];
            struct module *m = page_alloc();
            if (!m || !file->cmdline || !file->size) panic("boot module");
            m->next = list;
            list = m;
            m->data = file->address;
            m->size = file->size;
            const char *name = file->cmdline;
            m->tool = *name == '+';
            if (m->tool) ++name;
            for (size_t j = 0; name[j]; ++j) {
                if (j >= sizeof m->name - 1) panic("module name");
                m->name[j] = name[j];
            }
            vm_module((uintptr_t)m->data, m->size);
        }
    }
    size_t bytes = video_probe((uintptr_t)screen.pixels - direct.response->offset,
                               screen.height * screen.stride * 4);
    vm_activate((uintptr_t)screen.pixels, bytes);
    while (list) {
        struct module *m = list;
        list = m->next;
        if (!fs_publish(m->name, m->data, m->size, m->tool)) panic("system module");
        page_free(m);
    }
    kernel_main(screen);
}
