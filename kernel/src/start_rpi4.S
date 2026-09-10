// ЫвакОС - bare-metal вход для Raspberry Pi 4 (AArch64).
// Прошивка VideoCore грузит kernel8.img по 0x80000 и запускает ядро 0 на EL2
// (остальные ядра припаркованы прошивкой). Мы: паркуем не-главные ядра на всякий
// случай, спускаемся EL2→EL1, ставим стек, чистим BSS, зовём kmain.

.section ".text.boot"
.global _start
_start:
    // Только главное ядро (MPIDR.Aff0 == 0) идёт дальше, остальные - в спячку.
    mrs     x0, mpidr_el1
    and     x0, x0, #0xFF
    cbnz    x0, hang

    // На каком уровне исключений мы стартовали?
    mrs     x0, CurrentEL
    lsr     x0, x0, #2
    cmp     x0, #2
    b.ne    in_el1                 // если уже EL1 - пропускаем спуск

    // ---- Спуск EL2 -> EL1 ----
    ldr     x0, =0x30d00800        // SCTLR_EL1: RES1-биты, MMU и кэши выключены
    msr     sctlr_el1, x0

    mov     x0, #(1 << 31)         // HCR_EL2.RW = 1 - EL1 исполняется как AArch64
    msr     hcr_el2, x0

    mov     x0, #0x3c5             // SPSR_EL2: D,A,I,F маскированы, режим EL1h
    msr     spsr_el2, x0
    adr     x0, in_el1
    msr     elr_el2, x0
    eret

in_el1:
    // Стек (область за BSS, см. linker-rpi4.ld).
    ldr     x0, =_stack_top
    mov     sp, x0

    // Обнуляем .bss.
    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
1:  cmp     x0, x1
    b.ge    2f
    str     xzr, [x0], #8
    b       1b
2:
    bl      kmain

hang:
    wfe
    b       hang
