/* ЫвакОС - загрузка GDT/IDT и перезагрузка сегментов. */
.section .text

/* void gdt_flush(void* gdtr) - rdi = указатель на GDTR */
.global gdt_flush
gdt_flush:
    lgdt (%rdi)
    mov $0x10, %ax        /* селектор данных ядра */
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov %ax, %fs
    mov %ax, %gs
    pop %rdi              /* адрес возврата */
    mov $0x08, %rax       /* селектор кода ядра */
    push %rax
    push %rdi
    lretq                 /* far return -> перезагружает CS */

/* void idt_load(void* idtr) - rdi = указатель на IDTR */
.global idt_load
idt_load:
    lidt (%rdi)
    ret
