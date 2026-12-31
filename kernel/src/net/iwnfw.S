// Прошивка Intel WiFi Link 5100 и 5300 (iwlwifi-5000-5.ucode из linux-firmware).
// Лицензия: kernel/assets/firmware/LICENCE.iwlwifi_firmware (распространение
// в двоичном виде без изменений разрешено).
.section .rodata
.balign 16
.global yvak_iwn5000_fw
.global yvak_iwn5000_fw_end
yvak_iwn5000_fw:
.incbin "kernel/assets/firmware/iwlwifi-5000-5.ucode"
yvak_iwn5000_fw_end:
.section .note.GNU-stack,"",@progbits
