#include <sonia/abi.h>

.text
.global _start
_start:
    call main
    mov %eax, %edi
    mov $SONIA_EXIT, %eax
    int $0x80
    ud2
