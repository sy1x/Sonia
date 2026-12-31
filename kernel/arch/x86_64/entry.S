.text
.global _start
_start:
    cli
    cld
    leaq stack_top(%rip), %rsp
    xor %ebp, %ebp
    call boot
    ud2

.global load_tables
load_tables:
    lgdt (%rdi)
    pushq $8
    leaq 1f(%rip), %rax
    pushq %rax
    lretq
1:
    mov $16, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $24, %ax
    ltr %ax
    lidt (%rsi)
    ret

.macro trap n
    .pushsection .rodata
    .quad trap_\n
    .popsection
trap_\n:
    .if (\n != 8 && (\n < 10 || \n > 14) && \n != 17 && \n != 21 && \n != 29 && \n != 30)
        pushq $0
    .endif
    pushq $\n
    jmp fault
.endm

.section .rodata
.global traps
traps:
.text
.irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    trap \i
.endr
fault:
    cld
    mov %rsp, %rdi
    mov %cr2, %rsi
    andq $-16, %rsp
    call exception
    ud2

// Preserve all caller-saved registers and align the interrupted stack for C.
.global keyboard_irq
keyboard_irq:
    cld
    pushq %rax
    pushq %rcx
    pushq %rdx
    pushq %rdi
    pushq %rsi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %rbp
    movq %rsp, %rbp
    andq $-16, %rsp
    movq 88(%rbp), %rdi
    call keyboard_interrupt
    movq %rbp, %rsp
    popq %rbp
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rsi
    popq %rdi
    popq %rdx
    popq %rcx
    popq %rax
.global spurious_irq
spurious_irq:
interrupt_return:
    testb $3, 8(%rsp)
    jz 1f
    // Reject an invalid saved user RSP before IRET can fault in ring 0.
    testw $0xffff, 30(%rsp)
    jnz invalid_return
    btq $47, 24(%rsp)
    jc invalid_return
1:
    iretq
invalid_return:
    mov $-1, %edi
    jmp user_leave

.global timer_irq
timer_irq:
    pushq %rax
    incq timer_ticks(%rip)
    movb $0x20, %al
    outb %al, $0x20
    popq %rax
    jmp interrupt_return

// One suspended foreground caller. RSP0 points below its saved registers.
.bss
.balign 8
resume_stack:
    .quad 0
.text
.global user_enter
user_enter:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    pushfq
    cli
    movq %rsp, resume_stack(%rip)
    pushq %rdi
    pushq %rsi
    movq resume_stack(%rip), %rdi
    call set_kernel_stack
    popq %rsi
    popq %rdi
    // No floating-point context is exposed by the integer ABI.
    movq %cr0, %rax
    orq $8, %rax
    movq %rax, %cr0
    xor %eax, %eax
    mov %ax, %fs
    mov %ax, %gs
    mov $0x2b, %ax
    mov %ax, %ds
    mov %ax, %es
    pushq $0x2b
    pushq %rsi
    pushq $0x202
    pushq $0x33
    pushq %rdi
    xor %eax, %eax
    xor %ebx, %ebx
    xor %ecx, %ecx
    xor %edx, %edx
    xor %edi, %edi
    xor %esi, %esi
    xor %ebp, %ebp
    xor %r8d, %r8d
    xor %r9d, %r9d
    xor %r10d, %r10d
    xor %r11d, %r11d
    xor %r12d, %r12d
    xor %r13d, %r13d
    xor %r14d, %r14d
    xor %r15d, %r15d
    iretq

.global user_leave
user_leave:
    cli
    cld
    clts
    mov $16, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov %edi, %eax
    movq resume_stack(%rip), %rsp
    popfq
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

.global syscall_gate
syscall_gate:
    cld
    pushq %rcx
    pushq %rdx
    pushq %rdi
    pushq %rsi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    subq $8, %rsp
    movq %rdx, %rcx
    movq %rsi, %rdx
    movq %rdi, %rsi
    movq %rax, %rdi
    sti
    call system_call
    cli
    cmpb $0, process_cancel(%rip)
    jne cancelled
    addq $8, %rsp
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rsi
    popq %rdi
    popq %rdx
    popq %rcx
    jmp interrupt_return
cancelled:
    mov $-2, %edi
    jmp user_leave
