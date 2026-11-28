/* STM32F030R8: 64 KB flash, 8 KB RAM (DS9773 memory map) */

ENTRY(Reset_Handler)

MEMORY
{
	FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 64K
	RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 8K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);
_min_stack_size = 1024;
_image_record_offset = 0xc0;	/* LINK_IMAGE_RECORD_OFFSET, firmware/common/link/link_image.h */

SECTIONS
{
	.isr_vector :
	{
		KEEP(*(.isr_vector))
	} > FLASH

	ASSERT(SIZEOF(.isr_vector) <= _image_record_offset, "vector table overlaps the image record")

	.image_record ORIGIN(FLASH) + _image_record_offset :
	{
		KEEP(*(.image_record))
	} > FLASH

	.text :
	{
		*(.text .text.*)
		*(.rodata .rodata.*)
		. = ALIGN(4);
	} > FLASH

	.ARM.exidx :
	{
		*(.ARM.exidx .ARM.exidx.* .gnu.linkonce.armexidx.*)
	} > FLASH

	/*
	 * First in RAM so that its address does not depend on .data/.bss size: contents survive software and
	 * watchdog resets, and stay valid across firmware versions with the same layout.
	 */
	.noinit (NOLOAD) :
	{
		*(.noinit .noinit.*)
		. = ALIGN(4);
	} > RAM

	.data :
	{
		. = ALIGN(4);
		_sdata = .;
		*(.data .data.*)
		. = ALIGN(4);
		_edata = .;
	} > RAM AT > FLASH
	_sidata = LOADADDR(.data);

	.bss (NOLOAD) :
	{
		. = ALIGN(4);
		_sbss = .;
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(4);
		_ebss = .;
	} > RAM

	PROVIDE(end = _ebss);

	ASSERT(_estack - _ebss >= _min_stack_size, "less than _min_stack_size RAM left for the stack")

	.ARM.attributes 0 : { *(.ARM.attributes) }
}
