SECTIONS {
  . = 0x8c010000;
  .text : { *(.comeco) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  . = ALIGN(32); __bss_start = .;
  .bss (NOLOAD) : { *(.estado) *(.bss*) *(COMMON) }
  . = ALIGN(4); _end = .;
  /DISCARD/ : { *(.note*) *(.comment*) *(.eh_frame*) *(.got*) *(.gnu*) }
}
