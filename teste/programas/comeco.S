/* Os últimos 512 bytes da BIOS de teste: o processador começa no fim da memória (0xFFFFFFF0), em 16 bits; passa para 32 bits, copia o
   programa para a memória do console e pula para ele. Livre, feito aqui, sem nada da Microsoft. */
	.section .fim, "ax"
	.code16
real:
	.byte 0x33, 0xC0 /* xor: o começo e o fim têm o jeito do MCPX, para o app aceitar este arquivo no lugar dele */
	cli
	lgdtl	%cs:(gdt_reg - real + 0xFE00)
	movl	%cr0, %eax
	orb	$1, %al
	movl	%eax, %cr0
	ljmpl	$8, $protegido
	.code32
protegido:
	movw	$16, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movw	%ax, %fs
	movw	%ax, %gs
	movl	$0xFFFC0000, %esi
	movl	$0x00100000, %edi
	movl	$(0x3FE00 / 4), %ecx
	cld
	rep movsl
	movl	$0x000F0000, %esp
	movl	$principal, %eax
	jmp	*%eax
	.balign 8
gdt:
	.quad 0
	.quad 0x00CF9B000000FFFF
	.quad 0x00CF93000000FFFF
gdt_reg:
	.word 23
	.long gdt
	.org 0x1F0
	.code16
	jmp real
	.org 0x1FE
	.byte 0x02, 0xEE
