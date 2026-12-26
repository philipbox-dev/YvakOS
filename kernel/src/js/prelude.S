.section .rodata
.global yvak_js_prelude
yvak_js_prelude:
.incbin "kernel/src/js/prelude.js"
.byte 10
.incbin "kernel/src/js/webaudio.js"
.byte 0
.global yvak_js_tinymce
yvak_js_tinymce:
.incbin "kernel/src/js/tinymce.js"
.byte 0
