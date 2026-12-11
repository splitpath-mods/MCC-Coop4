/* Position-independent template. No game code is copied here. At the site:
   RDI=options, R13D=count, RBP=launch frame; RSP is 16-byte aligned.
   All incoming registers/XMM0..5 and flags survive the helper. Stock LEA/TEST
   then produces EAX and arithmetic flags exactly as the replaced instructions.
   The helper returns 0=stock, 1=accept, 2=reject. Runtime unwind records
   describe every stack depth and chain to the original validator unwind. */
.intel_syntax noprefix
.section .rdata,"dr"
.global h2_m1_unwind_steps, h2_m1_unwind_steps_end
h2_m1_unwind_steps:
.macro mark depth
.Lstep\@:
    .pushsection .rdata,"dr"
    .long .Lstep\@-h2_m1_stub_begin, \depth
    .popsection
.endm
.text
.global h2_m1_stub_begin, h2_m1_stub_end
.global h2_m1_stub_helper, h2_m1_stub_stock, h2_m1_stub_accept, h2_m1_stub_reject
h2_m1_stub_begin:
    mark 0
    pushfq
    mark 8
    push rax
    mark 16
    push rcx
    mark 24
    push rdx
    mark 32
    push r8
    mark 40
    push r9
    mark 48
    push r10
    mark 56
    push r11
    mark 64
    sub rsp, 0x80
    mark 192
    movdqu [rsp+0x20], xmm0
    movdqu [rsp+0x30], xmm1
    movdqu [rsp+0x40], xmm2
    movdqu [rsp+0x50], xmm3
    movdqu [rsp+0x60], xmm4
    movdqu [rsp+0x70], xmm5
    mov rcx, rdi
    mov edx, r13d
    mov r8, [rsp+0xf8] /* validator return: original RSP+0x38 */
    mov r9, rbp
    call [rip+h2_m1_stub_helper]
    cmp eax, 1
    je .Laccept
    cmp eax, 2
    je .Lreject
    jmp .Lstock
.macro restore
    movdqu xmm0, [rsp+0x20]
    movdqu xmm1, [rsp+0x30]
    movdqu xmm2, [rsp+0x40]
    movdqu xmm3, [rsp+0x50]
    movdqu xmm4, [rsp+0x60]
    movdqu xmm5, [rsp+0x70]
    add rsp, 0x80
    mark 64
    pop r11
    mark 56
    pop r10
    mark 48
    pop r9
    mark 40
    pop r8
    mark 32
    pop rdx
    mark 24
    pop rcx
    mark 16
    pop rax
    mark 8
    popfq
    mark 0
    lea eax, [r13-2]
    test eax, eax
.endm
.Lstock:
    mark 192
    restore
    jmp [rip+h2_m1_stub_stock]
.Laccept:
    mark 192
    restore
    jmp [rip+h2_m1_stub_accept]
.Lreject:
    mark 192
    restore
    jmp [rip+h2_m1_stub_reject]
    mark 0
.balign 8
h2_m1_stub_helper: .quad 0
h2_m1_stub_stock: .quad 0
h2_m1_stub_accept: .quad 0
h2_m1_stub_reject: .quad 0
h2_m1_stub_end:

.section .rdata,"dr"
h2_m1_unwind_steps_end:


