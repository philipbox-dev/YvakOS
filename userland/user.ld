/* ЫвакОС - компоновка пользовательской программы (плоский бинарник по 0x400000). */
ENTRY(_start)
SECTIONS {
    . = 0x400000;
    .text   : { *(.text.start) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data   : { *(.data .data.*) }
    .bss    : { *(.bss .bss.*) *(COMMON) }
}
