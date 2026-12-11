/* dsound.dll forwarders (Windows x64).
   Copyright (C) 2026 H2 Co-op 4 contributors. Licensed under GPL-3.0.

   One stub per export of System32\dsound.dll, in export-ordinal order
   (base 1). Stub N loads the real function pointer through h2_ds_resolve(N)
   and jumps to it, preserving the four register arguments. The ordinal table
   was read from dsound.dll 10.0.26100.1 and confirmed with GetProcAddress by
   ordinal; see research/15-scaffold.md (note: the earlier note 14 ordinal
   order was wrong).

   At entry rsp % 16 == 8 (after the caller's call). Four pushes + 0x28 keeps
   the stack 16-byte aligned for the resolve call. */
    .text

    .globl h2fwd_0
.seh_proc h2fwd_0
h2fwd_0:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $0, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_1
.seh_proc h2fwd_1
h2fwd_1:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $1, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_2
.seh_proc h2fwd_2
h2fwd_2:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $2, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_3
.seh_proc h2fwd_3
h2fwd_3:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $3, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_4
.seh_proc h2fwd_4
h2fwd_4:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $4, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_5
.seh_proc h2fwd_5
h2fwd_5:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $5, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_6
.seh_proc h2fwd_6
h2fwd_6:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $6, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_7
.seh_proc h2fwd_7
h2fwd_7:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $7, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_8
.seh_proc h2fwd_8
h2fwd_8:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $8, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_9
.seh_proc h2fwd_9
h2fwd_9:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $9, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_10
.seh_proc h2fwd_10
h2fwd_10:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $10, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .globl h2fwd_11
.seh_proc h2fwd_11
h2fwd_11:
    push %rcx
    .seh_stackalloc 8
    push %rdx
    .seh_stackalloc 8
    push %r8
    .seh_stackalloc 8
    push %r9
    .seh_stackalloc 8
    sub $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    mov $11, %ecx
    call h2_ds_resolve
    add $0x28, %rsp
    pop %r9
    pop %r8
    pop %rdx
    pop %rcx
    jmp *%rax
    .seh_endproc

    .section .rdata,"dr"
    .globl h2_ds_count
    .p2align 2
h2_ds_count: .long 12

h2str_0:  .asciz "DirectSoundCreate"
h2str_1:  .asciz "DirectSoundEnumerateA"
h2str_2:  .asciz "DirectSoundEnumerateW"
h2str_3:  .asciz "DllCanUnloadNow"
h2str_4:  .asciz "DllGetClassObject"
h2str_5:  .asciz "DirectSoundCaptureCreate"
h2str_6:  .asciz "DirectSoundCaptureEnumerateA"
h2str_7:  .asciz "DirectSoundCaptureEnumerateW"
h2str_8:  .asciz "GetDeviceID"
h2str_9:  .asciz "DirectSoundFullDuplexCreate"
h2str_10: .asciz "DirectSoundCreate8"
h2str_11: .asciz "DirectSoundCaptureCreate8"

    .p2align 3
    .globl h2_ds_names
h2_ds_names:
    .quad h2str_0
    .quad h2str_1
    .quad h2str_2
    .quad h2str_3
    .quad h2str_4
    .quad h2str_5
    .quad h2str_6
    .quad h2str_7
    .quad h2str_8
    .quad h2str_9
    .quad h2str_10
    .quad h2str_11
