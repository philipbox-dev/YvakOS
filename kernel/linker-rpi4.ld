/* ЫвакОС - компоновочный скрипт bare-metal ядра Raspberry Pi 4 (AArch64).
   Прошивка грузит kernel8.img по 0x80000. Без higher-half, без Limine. */

OUTPUT_FORMAT(elf64-littleaarch64)
ENTRY(_start)

SECTIONS
{
    . = 0x80000;

    .text : {
        KEEP(*(.text.boot))     /* _start строго первым */
        *(.text .text.*)
    }

    . = ALIGN(16);
    .rodata : { *(.rodata .rodata.*) }

    . = ALIGN(16);
    .data : { *(.data .data.*) }

    . = ALIGN(16);
    __bss_start = .;
    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    }
    . = ALIGN(16);
    __bss_end = .;

    /* Стек - за BSS, его НЕ чистит стартовый код (clear идёт по [__bss_start,__bss_end)). */
    . = ALIGN(16);
    . += 0x20000;               /* 128 КиБ стека */
    _stack_top = .;

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
        *(.comment)
    }
}
