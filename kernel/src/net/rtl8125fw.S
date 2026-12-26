.section .rodata
.balign 4
.global yvak_rtl8125_fw
.global yvak_rtl8125_fw_end
yvak_rtl8125_fw:
.incbin "kernel/third_party/rtl8125/rtl8125b-2.fw"
yvak_rtl8125_fw_end:
.section .note.GNU-stack,"",@progbits
