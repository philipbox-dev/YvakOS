/* ЫвакОС - растровый шрифт текстового режима: PSF2 8x16, кириллица и псевдографика
 * CP866, как в знакогенераторе VGA. Только для сборки "Текст" (desk/textvideo.cpp). */
.section .rodata
.balign 16
.global yvak_vgafont_start
yvak_vgafont_start:
    .incbin "kernel/assets/cyr_a8x16.psf"
.global yvak_vgafont_end
yvak_vgafont_end:
