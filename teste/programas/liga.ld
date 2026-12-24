/* Onde o Wii U espera cada parte: o código em 0x02000000 e os dados em 0x10000000. As duas funções do sistema que o programa usa para
   achar as outras ficam num endereço marcado: o rpx.py as transforma em importações */
OUTPUT_ARCH(powerpc)
ENTRY(inicio)
OSDynLoad_Acquire = 0xC0000010;
OSDynLoad_FindExport = 0xC0000018;
SECTIONS
{
	.text 0x02000000 : { *(.text .text.*) }
	.data 0x10000000 : { *(.rodata .rodata.*) *(.data .data.*) *(.sdata .sdata.* .sdata2 .sdata2.*) *(.bss .bss.* .sbss .sbss.* COMMON) . = ALIGN(4); LONG(0) }
	/DISCARD/ : { *(.comment) *(.gnu.attributes) *(.note.*) *(.eh_frame) }
}
