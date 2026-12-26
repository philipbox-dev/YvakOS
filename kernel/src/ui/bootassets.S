// ЫвакОС - слои логотипа для заставки. Заставка приходит раньше файловой
// системы, поэтому модули Limine ей не годятся, картинки лежат прямо в ядре.
.section .rodata
.macro asset name, file
.global \name\()_start
.global \name\()_end
.balign 8
\name\()_start:
    .incbin "\file"
\name\()_end:
.endm
asset yvak_boot_sign, "kernel/assets/boot-sign.qoi"
asset yvak_boot_gear, "kernel/assets/boot-gear.qoi"
asset yvak_boot_text, "kernel/assets/boot-text.qoi"
asset yvak_boot_os,   "kernel/assets/boot-os.qoi"
asset yvak_browser_logo, "kernel/assets/browser-logo.png"
asset yvak_browser_home, "kernel/assets/browser-home.html"
asset yvak_home_shop, "kernel/assets/home-shop.jpg"
asset yvak_home_aurora, "kernel/assets/home-aurora.jpg"
asset yvak_home_zen, "kernel/assets/home-zen.jpg"
asset yvak_home_plan, "kernel/assets/home-plan.jpg"
.section .note.GNU-stack,"",@progbits
