/* ЫвакОС - ресурсы нового интерфейса: шрифты (YKF2) и картинки (YKI2).
 * Генерируются tools/genuifont.py и tools/genuiicons.py, в репозитории лежат
 * уже готовыми - для сборки ни шрифты, ни rsvg-convert не нужны. В образ они идут
 * сжатыми (tools/packasset.py, папка gen сборки), распаковывает ui/packed.cpp. */
.section .rodata
.balign 16
.global yvak_uifont_start
yvak_uifont_start:
    .incbin "ui.ykf2.z"
.global yvak_uifont_end
yvak_uifont_end:
.balign 16
.global yvak_uiicons_start
yvak_uiicons_start:
    .incbin "ui.yki2.z"
.global yvak_uiicons_end
yvak_uiicons_end:
.balign 16
/* Векторные шрифты: tools/genfonts.py, внутри каждый файл уже сжат. */
.global yvak_fonts_start
yvak_fonts_start:
    .incbin "fonts.ypf"
.global yvak_fonts_end
yvak_fonts_end:
.section .note.GNU-stack,"",@progbits
