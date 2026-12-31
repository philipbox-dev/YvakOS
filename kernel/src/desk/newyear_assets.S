// ЫвакОС - новогодний отсчёт: рисунок цифр с логотипами (tools/gennewyear.py) и музыка (Philipbox).
.section .rodata
.global yvak_newyear_start
.global yvak_newyear_end
.global yvak_newyear_mp3_start
.global yvak_newyear_mp3_end
.balign 16
yvak_newyear_start:
    .incbin "newyear.bin"
yvak_newyear_end:
.balign 16
yvak_newyear_mp3_start:
    .incbin "newyear.mp3"
yvak_newyear_mp3_end:
.section .note.GNU-stack,"",@progbits
