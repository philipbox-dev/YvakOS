/* ЫвакОС - setjmp/longjmp для ядра: точка возврата главного цикла стола (ui/appguard).
 * Буфер: rbx, rbp, r12, r13, r14, r15, rsp, rip - по 8 байт. */
.section .text
.global kjmp_save
/* int kjmp_save(KJmpBuf* [rdi]): 0 при сохранении, не 0 при возврате через kjmp_jump */
kjmp_save:
    mov %rbx, 0(%rdi)
    mov %rbp, 8(%rdi)
    mov %r12, 16(%rdi)
    mov %r13, 24(%rdi)
    mov %r14, 32(%rdi)
    mov %r15, 40(%rdi)
    lea 8(%rsp), %rdx       /* rsp вызывающего, без адреса возврата */
    mov %rdx, 48(%rdi)
    mov (%rsp), %rdx        /* куда вернуться */
    mov %rdx, 56(%rdi)
    xor %eax, %eax
    ret

.global kjmp_jump
/* void kjmp_jump(KJmpBuf* [rdi], int [esi]) - не возвращается */
kjmp_jump:
    mov 0(%rdi), %rbx
    mov 8(%rdi), %rbp
    mov 16(%rdi), %r12
    mov 24(%rdi), %r13
    mov 32(%rdi), %r14
    mov 40(%rdi), %r15
    mov 48(%rdi), %rsp
    mov %esi, %eax
    test %eax, %eax
    jnz 1f
    inc %eax
1:  jmp *56(%rdi)
