EXTERN P5RVrOriginalMatrix:QWORD
EXTERN P5RVrMatrixBefore:PROC
EXTERN P5RVrMatrixAfter:PROC
PUBLIC P5RVrMatrixBridge
EXTERN P5RVrOriginalCpuCopy:QWORD
EXTERN P5RVrOriginalCpuFill:QWORD
EXTERN P5RVrCpuCapture:DWORD
EXTERN P5RVrCpuCopyBefore:PROC
EXTERN P5RVrCpuFillBefore:PROC
EXTERN P5RVrCpuCopyAfter:PROC
PUBLIC P5RVrCpuCopyBridge
PUBLIC P5RVrCpuFillBridge

SAVE_VOLATILES MACRO
    mov [rsp+20h],rax
    mov [rsp+28h],rcx
    mov [rsp+30h],rdx
    mov [rsp+38h],r8
    mov [rsp+40h],r9
    mov [rsp+48h],r10
    mov [rsp+50h],r11
    pushfq
    pop rax
    mov [rsp+58h],rax
    movdqu [rsp+60h],xmm0
    movdqu [rsp+70h],xmm1
    movdqu [rsp+80h],xmm2
    movdqu [rsp+90h],xmm3
    movdqu [rsp+0a0h],xmm4
    movdqu [rsp+0b0h],xmm5
ENDM
RESTORE_VOLATILES MACRO
    movdqu xmm0,[rsp+60h]
    movdqu xmm1,[rsp+70h]
    movdqu xmm2,[rsp+80h]
    movdqu xmm3,[rsp+90h]
    movdqu xmm4,[rsp+0a0h]
    movdqu xmm5,[rsp+0b0h]
    mov rcx,[rsp+28h]
    mov rdx,[rsp+30h]
    mov r8,[rsp+38h]
    mov r9,[rsp+40h]
    mov r10,[rsp+48h]
    mov r11,[rsp+50h]
    push QWORD PTR [rsp+58h]
    popfq
    mov rax,[rsp+20h]
ENDM
.code
P5RVrMatrixBridge PROC FRAME
    sub rsp,0c8h
    .allocstack 0c8h
    .endprolog

    cmp DWORD PTR [P5RVrCpuCapture],0
    jne matrixObserved
    lea rsp,[rsp+0c8h]
    jmp QWORD PTR [P5RVrOriginalMatrix]
matrixObserved:
    SAVE_VOLATILES
    mov r8,[rsp+0c8h]
    call P5RVrMatrixBefore
    RESTORE_VOLATILES
    call QWORD PTR [P5RVrOriginalMatrix]
    SAVE_VOLATILES
    call P5RVrMatrixAfter
    RESTORE_VOLATILES
    lea rsp,[rsp+0c8h]
    ret
P5RVrMatrixBridge ENDP
CPU_BRIDGE MACRO name,observer,original
LOCAL observed
name PROC FRAME
    sub rsp,0c8h
    .allocstack 0c8h
    .endprolog
    cmp DWORD PTR [P5RVrCpuCapture],0
    jne observed
    lea rsp,[rsp+0c8h]
    jmp QWORD PTR [original]
observed:
    SAVE_VOLATILES
    mov r9,[rsp+0c8h]
    call observer
    RESTORE_VOLATILES
    call QWORD PTR [original]
    SAVE_VOLATILES
    call P5RVrCpuCopyAfter
    RESTORE_VOLATILES
    lea rsp,[rsp+0c8h]
    ret
name ENDP
ENDM
CPU_BRIDGE P5RVrCpuCopyBridge,P5RVrCpuCopyBefore,P5RVrOriginalCpuCopy
CPU_BRIDGE P5RVrCpuFillBridge,P5RVrCpuFillBefore,P5RVrOriginalCpuFill
END
