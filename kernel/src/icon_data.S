/* ЫвакОС - встраивание набора иконок (формат YKI1, 48x48, альфа-покрытие).
 * Сгенерирован из kernel/assets/icons-src (SVG, Bootstrap Icons, MIT,
 * лицензия в kernel/assets/icons-src/LICENSE) командой:
 *   python3 tools/geniconset.py --size 48 --out kernel/assets/icons_48.yki */
.section .rodata
.balign 16
.global yvak_icons_start
yvak_icons_start:
#ifndef YVAK_LITE
    .incbin "kernel/assets/icons_48.yki"
#else
/* Облегчённая сборка: набора иконок в образе нет (48 КБ). Символы оставляем -
 * на них ссылается icon.cpp, - но заголовок делаем заведомо неверным, и
 * icon::init() честно вернёт false, а отрисовка уйдёт на примитивы. */
    .byte 0, 0, 0, 0
#endif
.global yvak_icons_end
yvak_icons_end:
