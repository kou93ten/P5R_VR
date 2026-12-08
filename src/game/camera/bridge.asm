EXTERN P5RCameraActive:DWORD
EXTERN P5RCameraOriginalBefore:QWORD
EXTERN P5RCameraOriginalAfter:QWORD
EXTERN P5RCameraBefore:PROC
EXTERN P5RCameraAfter:PROC
PUBLIC P5RCameraBeforeBridge
PUBLIC P5RCameraAfterBridge
SAVE_STATE MACRO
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
RESTORE_STATE MACRO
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
CAMERA_BRIDGE MACRO name,observer,original
LOCAL active
name PROC
    pushfq
    cmp DWORD PTR [P5RCameraActive],0
    jne active
    popfq
    jmp QWORD PTR [original]
active:
    popfq
    lea rsp,[rsp-0c0h]
    SAVE_STATE
    mov rcx,rbx
    mov rdx,rsi
    call observer
    RESTORE_STATE
    lea rsp,[rsp+0c0h]
    jmp QWORD PTR [original]
name ENDP
ENDM
CAMERA_BRIDGE P5RCameraBeforeBridge,P5RCameraBefore,P5RCameraOriginalBefore
CAMERA_BRIDGE P5RCameraAfterBridge,P5RCameraAfter,P5RCameraOriginalAfter
END
