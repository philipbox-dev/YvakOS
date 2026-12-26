// ЫвакОС - таблица схемы Telegram в образе ядра.
.section .rodata
.global yvak_tl_start
.global yvak_tl_end
.balign 8
yvak_tl_start:
    .incbin "kernel/assets/tl.bin"
yvak_tl_end:
.section .note.GNU-stack,"",@progbits
