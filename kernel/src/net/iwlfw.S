// Прошивки Intel Wireless 7260 / 3160 (iwlwifi-*-17.ucode из linux-firmware).
// Лицензия: kernel/assets/firmware/LICENCE.iwlwifi_firmware (распространение
// в двоичном виде без изменений разрешено).
.section .rodata
.balign 16
.global yvak_iwl7260_start
.global yvak_iwl7260_end
yvak_iwl7260_start:
.incbin "kernel/assets/firmware/iwlwifi-7260-17.ucode"
yvak_iwl7260_end:
.balign 16
.global yvak_iwl3160_start
.global yvak_iwl3160_end
yvak_iwl3160_start:
.incbin "kernel/assets/firmware/iwlwifi-3160-17.ucode"
yvak_iwl3160_end:
.section .note.GNU-stack,"",@progbits
