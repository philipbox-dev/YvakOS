.section .rodata
.balign 4
.global yvak_rt3070_fw
.global yvak_rt3070_fw_end
yvak_rt3070_fw:
.incbin "kernel/third_party/rt3070/rt2870.bin"
yvak_rt3070_fw_end:
.section .note.GNU-stack,"",@progbits
