/* ЫвакОС - вход программ Linux в ядро инструкцией syscall.
 *
 * syscall не меняет стек: беру его из TSS текущего ядра процессора (rsp0 - вершина
 * стека ядра текущего потока). До TSS добираюсь через swapgs: KERNEL_GS_BASE каждого
 * ядра указывает на его TSS (linux::initCpu). Пользовательский rsp на миг кладу в
 * неиспользуемое поле TSS rsp2. Прерывания тут выключены (IF снимает маска FMASK).
 * Дальше собираю тот же кадр, что у прерываний (вектор 0x82), и ухожу в общий путь
 * isr_common: выход тоже общий, через iretq (sysret требовал бы другой порядок GDT). */
.section .text
.global lx_syscall_entry
lx_syscall_entry:
    swapgs
    movq %rsp, %gs:20          /* tss.rsp2 = rsp программы */
    movq %gs:4, %rsp           /* tss.rsp0 = стек ядра потока */
    pushq $0x23                /* ss */
    pushq %gs:20               /* rsp */
    swapgs
    pushq %r11                 /* rflags, их сохранил syscall */
    pushq $0x1B                /* cs */
    pushq %rcx                 /* rip, его сохранил syscall */
    pushq $0                   /* код ошибки */
    pushq $0x82                /* вектор: системный вызов Linux */
    jmp isr_common

/* Войти в программу Linux с полным набором регистров (новая задача, fork, clone).
 * rdi - кадр как у isr_common: rax..r15, вектор, код ошибки, rip, cs, rflags, rsp, ss. */
.global lx_enter_frame
lx_enter_frame:
    cli
    movq %rdi, %rsp
    popq %rax
    popq %rbx
    popq %rcx
    popq %rdx
    popq %rsi
    popq %rdi
    popq %rbp
    popq %r8
    popq %r9
    popq %r10
    popq %r11
    popq %r12
    popq %r13
    popq %r14
    popq %r15
    addq $16, %rsp
    iretq
