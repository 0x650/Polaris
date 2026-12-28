section .text

global memcpy:function
global memset:function
global memmove:function
global memcmp:function

memcpy:
    mov rcx, rdx
    mov rax, rdi
    rep movsb
    ret

memset:
    push rdi
    mov rax, rsi
    mov rcx, rdx
    rep stosb
    pop rax
    ret

global memset32
memset32:
    push rdi
    mov rax, rsi
    mov rcx, rdx
    rep stosd
    pop rax
    ret

memmove:
    mov rcx, rdx
    mov rax, rdi

    cmp rdi, rsi
    ja .copy_backwards

    rep movsb
    jmp .done

  .copy_backwards:
    lea rdi, [rdi+rcx-1]
    lea rsi, [rsi+rcx-1]
    std
    rep movsb
    cld

  .done:
    ret

memcmp:
    mov rcx, rdx
    repe cmpsb
    je .equal

    mov al, byte [rdi-1]
    sub al, byte [rsi-1]
    movsx rax, al
    jmp .done

  .equal:
    xor eax, eax

  .done:
    ret
