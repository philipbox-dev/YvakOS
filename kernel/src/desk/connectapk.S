// ЫвакОС - приложение Ывак Connect для Android, чтобы ставить его без интернета (connect/, tools/connect_apk.sh).
.section .rodata
.global yvak_connect_apk_start
.global yvak_connect_apk_end
.balign 8
yvak_connect_apk_start:
    .incbin "connect.apk"
yvak_connect_apk_end:
.section .note.GNU-stack,"",@progbits
