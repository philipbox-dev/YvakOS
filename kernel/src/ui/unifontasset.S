// ЫвакОС - запасной шрифт GNU Unifont в образе ядра (см. tools/genunifont.py).
.section .rodata
.global yvak_unifont_start
.global yvak_unifont_end
.balign 8
yvak_unifont_start:
    .incbin "unifont.bin.z"
yvak_unifont_end:
.section .note.GNU-stack,"",@progbits
