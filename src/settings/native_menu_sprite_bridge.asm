option casemap:none
EXTERN P5RNativeMenuSpriteOriginal:QWORD
EXTERN P5RNativeMenuTryValueSprite:PROC
.code
P5RNativeMenuSpriteBridge PROC FRAME
    sub rsp,0A8h
    .allocstack 0A8h
    .endprolog
    mov [rsp+20h],rcx
    mov [rsp+28h],rdx
    mov [rsp+30h],r8
    mov [rsp+38h],r9
    movdqu [rsp+40h],xmm0
    movdqu [rsp+50h],xmm1
    movdqu [rsp+60h],xmm2
    movdqu [rsp+70h],xmm3
    lea rcx,[rsp+20h]
    lea rdx,[rsp+0A8h]
    call P5RNativeMenuTryValueSprite
    test al,al
    jnz handled
    mov rcx,[rsp+20h]
    mov rdx,[rsp+28h]
    mov r8,[rsp+30h]
    mov r9,[rsp+38h]
    movdqu xmm0,[rsp+40h]
    movdqu xmm1,[rsp+50h]
    movdqu xmm2,[rsp+60h]
    movdqu xmm3,[rsp+70h]
    add rsp,0A8h
    jmp QWORD PTR [P5RNativeMenuSpriteOriginal]
handled:
    xor eax,eax
    add rsp,0A8h
    ret
P5RNativeMenuSpriteBridge ENDP
END
