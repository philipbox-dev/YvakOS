.section .rodata
.balign 4
.global yvak_rtl8168h_fw
.global yvak_rtl8168h_fw_end
yvak_rtl8168h_fw:
.incbin "kernel/third_party/rtl8168/rtl8168h-2.fw"
yvak_rtl8168h_fw_end:
.section .note.GNU-stack,"",@progbits
