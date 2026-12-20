; MSVC x64 counterpart of the two deterministic test functions in host.cpp.
EXTERN g_world:QWORD
.const
damage_tag BYTE "PLAYER_TAKE_DAMAGE",0
.code
ALIGN 16
TakeDamage PROC FRAME
    push rbx
    .pushreg rbx
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rbx, rcx
    lea rax, damage_tag
    sub DWORD PTR [rbx+10h], edx
    mov eax, DWORD PTR [rbx+10h]
    add rsp, 20h
    pop rbx
    ret
TakeDamage ENDP

ALIGN 16
GetPlayer PROC
    mov rax, g_world
    test rax, rax
    je short done
    mov rax, [rax+8]
done:
    ret
GetPlayer ENDP
END
