// Прошивка Intel Wi-Fi 6 AX201 (iwlwifi-so-a0-hr-b0-77.ucode из linux-firmware).
// Лицензия: kernel/assets/firmware/LICENCE.iwlwifi_firmware (распространение
// в двоичном виде без изменений разрешено).
.section .rodata
.balign 16
.global yvak_iwx_so_hr_fw
.global yvak_iwx_so_hr_fw_end
yvak_iwx_so_hr_fw:
.incbin "kernel/assets/firmware/iwlwifi-so-a0-hr-b0-77.ucode"
yvak_iwx_so_hr_fw_end:
.section .note.GNU-stack,"",@progbits
