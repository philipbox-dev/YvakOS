// ЫвакОС - картинки эмодзи в образе ядра.
.section .rodata
.global yvak_emoji_start
.global yvak_emoji_end
.balign 8
yvak_emoji_start:
    .incbin "kernel/assets/emoji.bin"
yvak_emoji_end:
.section .note.GNU-stack,"",@progbits
