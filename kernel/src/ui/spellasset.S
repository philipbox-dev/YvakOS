// ЫвакОС - словари орфографии в образе ядра (см. tools/genspell.py).
.section .rodata
.global yvak_spell_ru_start
.global yvak_spell_ru_end
.global yvak_spell_en_start
.global yvak_spell_en_end
.balign 8
yvak_spell_ru_start:
    .incbin "spell-ru.bin.z"
yvak_spell_ru_end:
.balign 8
yvak_spell_en_start:
    .incbin "spell-en.bin.z"
yvak_spell_en_end:
.section .note.GNU-stack,"",@progbits
