OUTPUT_FORMAT(binary)
SECTIONS
{
	. = 0x8000;
	.text : { *(.start) *(.text*) }
	.rodata : { *(.rodata*) }
	.data : { *(.data*) }
	. = ALIGN(4);
	__bss = .;
	.bss : { *(.bss*) *(COMMON) }
	__end = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
