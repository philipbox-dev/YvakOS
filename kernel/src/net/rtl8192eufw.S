.section .rodata
.balign 4
.global yvak_rtl8192eu_fw
.global yvak_rtl8192eu_fw_end
yvak_rtl8192eu_fw:
.incbin "kernel/third_party/rtl8192eu/rtl8192eu_nic.bin"
yvak_rtl8192eu_fw_end:
.section .note.GNU-stack,"",@progbits
