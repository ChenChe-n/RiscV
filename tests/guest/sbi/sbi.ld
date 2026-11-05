OUTPUT_ARCH(riscv)
ENTRY(_start)

/* SBI 固件与它的监督级负载链成一个镜像：机器入口在 0x8000_0000，
 * 宿主经 load_vm 一次装载。主栈与陷入帧的约定见 start.S。 */

SECTIONS {
    . = 0x80000000;
    .text   : { *(.text.init) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) *(.srodata .srodata.*) }
    .data   : { *(.sdata .sdata.*) *(.data .data.*) }
    .bss    : { *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) }
    . = ALIGN(16);
    _bss_start = ADDR(.bss);
    _end = .;
}

/* 栈顶贴着虚拟机内存上限的镜像上方：测试台的 RAM 只到 0x8001_0000，
 * 栈往下 16 KiB，与镜像尾部之间留足空隙 */
PROVIDE(_stack_top = 0x8000F000);
