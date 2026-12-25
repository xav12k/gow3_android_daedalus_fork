SECTIONS
{
  . = 0x400;
  .text : { *(.text .text.*) }
  . = 0x1000;
  .rodata : { *(.rodata .rodata.*) *(.data.rel.ro*) }
  .eh_frame_hdr : { *(.eh_frame_hdr) }
  .eh_frame : { KEEP(*(.eh_frame)) }
  ASSERT(. <= 0x1800, "too large")
  . = 0x1c00;
  host = .;
  . = 0x1c40;
  .data : { *(.data .data.*) *(.got .got.*) }
  .bss : { *(.bss .bss.*) *(COMMON) }
  ASSERT(. <= 0x2000, "too large")
  /DISCARD/ : { *(.dynamic .dynsym .dynstr .hash .gnu.hash .comment .note*) }
}
