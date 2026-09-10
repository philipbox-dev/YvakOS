/* ЫвакОС - встраивание системного шрифта (формат YKF1, 13x21, кириллица,
 * альфа-сглаживание). Сгенерирован из kernel/assets/Hack-Regular.ttf командой:
 *   python3 tools/genfont.py kernel/assets/Hack-Regular.ttf \
 *           kernel/assets/hack_13x21.ykf --pt 16
 * (Hack - MIT/SRC foundry, лицензия в kernel/assets/Hack-LICENSE.md.) */
.section .rodata
.balign 16
.global yvak_font_start
yvak_font_start:
    .incbin "kernel/assets/hack_13x21.ykf"
.global yvak_font_end
yvak_font_end:
