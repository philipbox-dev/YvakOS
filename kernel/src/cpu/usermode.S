/* ЫвакОС - переход в кольцо 3 через iretq. */
.section .text
.global enter_ring3
/* void enter_ring3(uint64_t rip [rdi], uint64_t rsp [rsi]) */
enter_ring3:
    mov $0x23, %ax          /* пользовательские данные (RPL=3) */
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    pushq $0x23             /* ss  */
    pushq %rsi              /* rsp */
    pushq $0x202            /* rflags (IF=1) */
    pushq $0x1B             /* cs (user code, RPL=3) */
    pushq %rdi              /* rip */
    iretq

/* void enter_ring3_arg(uint64_t rip [rdi], uint64_t rsp [rsi], uint64_t arg [rdx]) */
.global enter_ring3_arg
enter_ring3_arg:
    mov $0x23, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    pushq $0x23
    pushq %rsi
    pushq $0x202
    pushq $0x1B
    pushq %rdi
    mov %rdx, %rdi          /* аргумент потока */
    xor %eax, %eax
    xor %edx, %edx
    xor %esi, %esi
    iretq
