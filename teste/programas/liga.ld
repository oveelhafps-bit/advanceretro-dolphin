SECTIONS {
  . = 0x00100000;
  .text : { *(.text .text.* .rodata .rodata.* .data .data.*) }
  . = 0xFFFFFE00;
  .fim : { *(.fim) }
  /DISCARD/ : { *(.comment .note* .eh_frame*) }
  . = 0x00200000;
  .bss (NOLOAD) : { __bss_ini = .; *(.bss .bss.* COMMON) __bss_fim = .; }
}
