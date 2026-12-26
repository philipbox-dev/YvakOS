/* ЫвакОС - образ vDSO (kernel/src/lx/vdso, собирает Makefile) внутри ядра. */
.section .rodata
.balign 4096
.global yvak_vdso_start
yvak_vdso_start:
.incbin "build/vdso.so"
.global yvak_vdso_end
yvak_vdso_end:
