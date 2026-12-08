option casemap:none
EXTERN FPCoverHandoffContinue:QWORD
EXTERN FPCoverRejectedHandoffs:QWORD
PUBLIC FPCoverHandoffBridge
.code

FPCoverHandoffBridge PROC
    test rdi,rdi
    jz missing
    mov rax,[rdi+0b8h]
    jmp QWORD PTR [FPCoverHandoffContinue]
missing:
    lock inc QWORD PTR [FPCoverRejectedHandoffs]
    xor eax,eax
    jmp QWORD PTR [FPCoverHandoffContinue]
FPCoverHandoffBridge ENDP
END
