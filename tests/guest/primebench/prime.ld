OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS {
    . = 0x80000000;
    .text   : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .sdata  : { *(.sdata .sdata.*) *(.data .data.*) }
    .sbss   : { *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) }
    . = ALIGN(16);
}

PROVIDE(_stack_top = 0x83FF8000);
