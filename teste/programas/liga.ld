/* os endereços de um programa comum de 3DS: código, constantes e dados, cada um na sua página */
ENTRY(_start)
SECTIONS
{
    . = 0x00100000;
    .text : { *(.comeco) *(.text*) }
    . = 0x00110000;
    .rodata : { *(.rodata*) }
    . = 0x00120000;
    .data : { *(.estado) *(.data*) }
    . = ALIGN(0x1000);
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
    fim = .;
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) *(.note*) }
}
