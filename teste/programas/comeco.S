! começo do programa: arruma a pilha e chama o C. Também é o setor de partida do disco (que só pula para cá)
    .section .comeco, "ax"
    .globl _inicio
_inicio:
    mov.l   pilha, r15
    mov.l   zero1, r0
    mov.l   zero2, r1
    mov     #0, r2
1:  cmp/hs  r1, r0
    bt      2f
    mov.l   r2, @r0
    bra     1b
    add     #4, r0
2:  mov.l   alvo, r0
    jmp     @r0
    nop
    .align 2
pilha: .long 0x8cff0000
zero1: .long __bss_start
zero2: .long _end
alvo:  .long principal
