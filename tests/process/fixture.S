#include <sonia/abi.h>

.text
.global _start
_start:
    mov %cs, %ax
    and $3, %eax
    cmp $3, %eax
    jne failed
    test $15, %rsp
    jnz failed
    cmpq $0, buffer(%rip)
    jne failed
    movq $1, buffer(%rip)
    mov $999, %eax
    int $0x80
    cmp $SONIA_UNKNOWN, %rax
    jne failed
    mov $SONIA_DISPLAY, %eax
    mov $SONIA_DISPLAY_TEXT, %edi
    mov $20, %esi
    xor %edx, %edx
    int $0x80
    cmp $SONIA_DENIED, %rax
    jne failed
    mov $SONIA_HEAP, %eax
    mov $8192, %edi
    int $0x80
    test %rax, %rax
    js failed
    mov %rax, %r12
    cmpq $0, 4096(%r12)
    jne failed
    movq $123, 4096(%r12)
    mov $SONIA_HEAP, %eax
    mov $4096, %edi
    int $0x80
    mov $SONIA_PRINT, %eax
    lea 4095(%r12), %rdi
    mov $2, %esi
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    mov $SONIA_PRINT, %eax
    mov $-1, %rdi
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed

    // An output entry cannot straddle the released second heap page.
    mov $SONIA_LIST, %eax
    lea path(%rip), %rdi
    mov $4, %esi
    lea 4088(%r12), %rdx
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    mov $SONIA_STAT, %eax
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    mov $SONIA_COPY, %eax
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    // A valid descriptor cannot authorize a nested buffer outside user RAM.
    movq %r12, (%r12)
    movq $(SONIA_TEXT_MAX + 1), 8(%r12)
    mov $SONIA_SAVE, %eax
    mov $9, %esi
    mov %r12, %rdx
    int $0x80
    cmp $SONIA_FULL, %rax
    jne failed
    movq %r12, (%r12)
    movq $4097, 8(%r12)
    mov $SONIA_SAVE, %eax
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    movq $-1, (%r12)
    movq $1, 8(%r12)
    mov $SONIA_SAVE, %eax
    mov $9, %esi
    mov %r12, %rdx
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    mov $SONIA_OPEN, %eax
    lea path(%rip), %rdi
    mov $9, %esi
    mov $SONIA_REPLACE, %edx
    int $0x80
    test %rax, %rax
    jle failed
    mov %rax, %rdi
    mov $SONIA_WRITE, %eax
    lea message(%rip), %rsi
    mov $4, %edx
    int $0x80
    cmp $4, %rax
    jne failed
    mov $SONIA_SEEK, %eax
    xor %esi, %esi
    int $0x80
    test %rax, %rax
    jnz failed
    mov $SONIA_READ, %eax
    lea message(%rip), %rsi
    int $0x80
    cmp $SONIA_ADDRESS, %rax
    jne failed
    mov $SONIA_READ, %eax
    lea buffer(%rip), %rsi
    int $0x80
    cmp $4, %rax
    jne failed
    mov $SONIA_CLOSE, %eax
    int $0x80
    test %rax, %rax
    jnz failed
    mov $SONIA_CLOSE, %eax
    int $0x80
    cmp $SONIA_HANDLE, %rax
    jne failed
    mov $SONIA_PRINT, %eax
    lea buffer(%rip), %rdi
    mov $4, %esi
    int $0x80
    cmp $4, %rax
    jne failed
    mov $SONIA_EXIT, %eax
    mov $7, %edi
    int $0x80
failed:
    mov $SONIA_EXIT, %eax
    mov $99, %edi
    int $0x80

.section .rodata
path: .ascii "/tmp/test"
message: .ascii "abc\n"
.bss
.balign 8
buffer: .skip 4096

.text
.global kernel, readonly, guard, nx, privileged, loop, key, term, dropped
kernel:
    mov $SONIA_OPEN, %eax
    lea path(%rip), %rdi
    mov $9, %esi
    mov $SONIA_REPLACE, %edx
    int $0x80
    test %rax, %rax
    jle failed
    mov $0xffffffff80000000, %rax
    mov (%rax), %rax
    jmp failed
readonly:
    movb $1, _start(%rip)
    jmp failed
guard:
    sub $65536, %rsp
    pushq $1
    jmp failed
nx:
    pushq $0
    jmp *%rsp
privileged:
    cli
    jmp failed
loop:
    pause
    jmp loop
key:
    mov $SONIA_KEY, %eax
    int $0x80
    mov %rax, %rdi
    xor %eax, %eax
    int $0x80
term:
    mov $SONIA_CLEAR, %eax
    int $0x80
    mov $SONIA_POSITION, %eax
    mov $80, %edi
    int $0x80
    cmp $SONIA_INVALID, %rax
    jne failed
    mov $SONIA_POSITION, %eax
    xor %edi, %edi
    xor %esi, %esi
    int $0x80
    test %rax, %rax
    jnz failed
    mov $SONIA_CELL, %eax
    mov $0x141, %edx
    int $0x80
    test %rax, %rax
    jnz failed
    xor %eax, %eax
    int $0x80
dropped:
    mov $SONIA_HEAP, %eax
    mov $4096, %edi
    int $0x80
    mov %rax, %rbx
    mov $SONIA_HEAP, %eax
    xor %edi, %edi
    int $0x80
    mov (%rbx), %rax
    jmp failed

.global badstack
badstack:
    movabs $0x800000000000, %rsp
    mov $999, %eax
    int $0x80
    jmp failed
