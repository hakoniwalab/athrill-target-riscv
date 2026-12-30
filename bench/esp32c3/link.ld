ENTRY(_start)
SECTIONS
{
	.text 0x40380000 : { *(.text.start) *(.text*) }
	.data 0x3fc90000 : { *(.rodata*) *(.srodata*) *(.data*) *(.sdata*) }
	.bss : { *(.sbss*) *(.bss*) *(COMMON) }
	stack_top = 0x3fcc0000;
}
