/* Code at the instruction address of SRAM 1, data behind it at the data address. The two are 0x700000 apart. */
ENTRY(_start)
SECTIONS
{
	.text 0x40380000 : { *(.text.start) *(.text*) }
	.data (ALIGN(ADDR(.text) + SIZEOF(.text), 4096) - 0x700000) : { *(.rodata*) *(.srodata*) *(.data*) *(.sdata*) }
	.bss : { *(.sbss*) *(.bss*) *(COMMON) }
	.flash 0x42000000 : { *(.flash) }
	stack_top = 0x3fce0000;
}
