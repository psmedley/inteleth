ENTRY(_start)
SECTIONS {
  . = 0x100000;
  .text : { *(.multiboot) *(.text*) }
  .rodata : { *(.rodata*) }
  .sim16 : { *(.sim16) }
  .data : { *(.data*) }
  .bss : { *(.bss*) *(COMMON) }
  end = .;
}
