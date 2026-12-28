OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)
PHDRS {
    requests PT_LOAD FLAGS(6);
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    . = 0xffffffff80000000;
    image_base = .;
    .requests : {
        KEEP(*(.requests.start))
        KEEP(*(.requests))
        KEEP(*(.requests.end))
    } :requests
    .text ALIGN(4096) : { text_start = .; *(.text .text.*) } :text
    .rodata ALIGN(4096) : { rodata_start = .; *(.rodata .rodata.*) } :rodata
    .data ALIGN(4096) : { data_start = .; *(.data .data.*) } :data
    .bss : { *(.bss .bss.* COMMON) } :data
    .stacks ALIGN(4096) (NOLOAD) : {
        stack_guard = .;
        . += 4096;
        . += 64K;
        stack_top = .;
        . += 4096;
        . += 16K;
        fault_top = .;
        . += 4096;
        . += 16K;
        emergency_top = .;
    } :data
    /DISCARD/ : { *(.eh_frame* .note* .comment) }
}
