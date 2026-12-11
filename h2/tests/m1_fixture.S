.intel_syntax noprefix
.text
.global H2TestRun, H2TestAccept, H2TestReject
/* RCX=entry RDX=options R8D=count R9=result (24 qwords).
   Mimic validator's aligned mid-function stack and preserved launch RBP. */
H2TestRun:
    push rbp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 0x60
    mov [rsp+0x48], rcx
    mov r12, r9
    mov rdi, rdx
    lea rbp, [rdx+0x70]
    mov r13d, r8d
    mov rbx, 0x1111
    mov rsi, 0x2222
    mov r14, 0x3333
    mov r15, 0x4444
    mov rcx, 0x5555
    mov rdx, 0x6666
    mov r8, 0x7777
    mov r9, 0x8888
    mov r10, 0x9999
    mov r11, 0xaaaa
    mov rax, 0x12345678
    pcmpeqd xmm0,xmm0
    movdqu xmm1,xmm0
    movdqu xmm2,xmm0
    movdqu xmm3,xmm0
    movdqu xmm4,xmm0
    movdqu xmm5,xmm0
    mov qword ptr [rsp+0x30],0x8944e1
    push 0x203
    popfq
    call [rsp+0x48]
    add rsp, 0x60
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rdi
    pop rbx
    pop rbp
    ret
H2TestAccept:
    push 1
    jmp .Lcapture
H2TestReject:
    push 2
.Lcapture:
    pushfq
    pop qword ptr [r12]
    mov [r12+8],rax
    mov [r12+16],rcx
    mov [r12+24],rdx
    mov [r12+32],r8
    mov [r12+40],r9
    mov [r12+48],r10
    mov [r12+56],r11
    mov [r12+64],rbx
    mov [r12+72],rsi
    mov [r12+80],rdi
    mov [r12+88],rbp
    mov [r12+96],r13
    mov [r12+104],r14
    mov [r12+112],r15
    pop qword ptr [r12+120]
    movdqu [r12+128],xmm0
    movdqu [r12+144],xmm1
    movdqu [r12+160],xmm2
    movdqu [r12+176],xmm3
    movdqu [r12+192],xmm4
    movdqu [r12+208],xmm5
    ret
