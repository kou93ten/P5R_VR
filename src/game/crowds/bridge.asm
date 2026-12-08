EXTERN P5RCrowdActive:DWORD
EXTERN P5RCrowdPercent:DWORD
EXTERN P5RCrowdRequested:QWORD
EXTERN P5RCrowdGenerated:QWORD
EXTERN P5RCrowdCalls:QWORD
EXTERN P5RCrowdResumeA:QWORD
EXTERN P5RCrowdResumeB:QWORD
PUBLIC P5RCrowdBridgeA
PUBLIC P5RCrowdBridgeB
.code

CROWD_BRIDGE MACRO name,resume
LOCAL done,native
name PROC
    pushfq
    push rcx
    push rdx
    movzx eax,BYTE PTR [r13+2]
    lock inc QWORD PTR [P5RCrowdCalls]
    lock add QWORD PTR [P5RCrowdRequested],rax
    cmp DWORD PTR [P5RCrowdActive],0
    je done
    test eax,eax
    je done
    imul eax,DWORD PTR [P5RCrowdPercent]
    xor edx,edx
    mov ecx,100
    div ecx
    test eax,eax
    jne done
    mov eax,1
done:
    lock add QWORD PTR [P5RCrowdGenerated],rax
    pop rdx
    pop rcx
    popfq
    jmp QWORD PTR [resume]
name ENDP
ENDM
CROWD_BRIDGE P5RCrowdBridgeA,P5RCrowdResumeA
CROWD_BRIDGE P5RCrowdBridgeB,P5RCrowdResumeB
END
