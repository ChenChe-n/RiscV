/* SBI 固件（机器模式）：监督级负载的环境调用服务与进入前的机器布置。
 *
 * 启动序列：mtimecmp 拉满（比什么中断都晚）→ PMP 两道 NAPOT 放开
 * 低 2 GiB 与固件所在的 1 GiB → 同步异常与 S 级中断委派给 S →
 * menvcfg.STCE / mcounteren.CY|TM|IR 开门 → 装好陷入向量与 IPI 转发
 * 所需的 MSIP 使能 → mret 进负载，寄存器按启动约定放好：
 * a0 = hartid、a1 = DTB 物理地址（暂未生成，置零）、a2 = 0。
 *
 * 服务面按 SBI v2 编码（EID 在 a7、FID 在 a6），另留 v0.1 遗留
 * 接口给 earlycon：console_putchar 的 ecall 版本在页表建好之前
 * 就要能用，所以只依赖寄存器与 UART，不碰内存布局。 */

#include <stdint.h>

typedef unsigned long ulong;

#define UART_BASE     0x10010000UL
#define MSIP_REG      0x02000000UL
#define MTIMECMP_REG  0x02004000UL

/* SBI 错误码 */
#define SBI_OK             0L
#define SBI_ERR_FAILED    -1L
#define SBI_ERR_NOT_SUPPORTED -2L

/* 扩展 ID */
#define EID_BASE     0x10UL
#define EID_TIME     0x54494D45UL
#define EID_CONSOLE  0x434F4E53UL
#define EID_IPI      0x735049UL
#define EID_SRST     0x53525354UL

/* 陷入帧槽位（单位 8 字节），见 start.S 的帧布局 */
#define F_A0 9
#define F_A1 10
#define F_A6 15
#define F_A7 16

#define csr_read(csr) ({ ulong v__; asm volatile("csrr %0, " #csr : "=r"(v__)); v__; })
#define csr_write(csr, v__) asm volatile("csrw " #csr ", %0" :: "r"(v__))
#define csr_set(csr, v__)   asm volatile("csrs " #csr ", %0" :: "r"(v__))

void sbi_main(void);
ulong sbi_trap(ulong *f);

extern void trap_entry(void);
#ifndef SBI_JUMP_KERNEL
extern void payload_main(ulong hartid, ulong dtb);
#endif

static void uart_putc(char ch) {
    while ((*(volatile uint8_t *)(UART_BASE + 5) & 0x20) == 0) {
    }
    *(volatile uint8_t *)UART_BASE = (uint8_t)ch;
}

/* ---- 启动 ---------------------------------------------------------------- */

void sbi_main(void) {
    /* 机器级定时器比较值先拉满，比后面任何中断使能都早 */
    *(volatile uint64_t *)MTIMECMP_REG = ~(uint64_t)0;

    /* PMP 两道 NAPOT：[0, 1 GiB) 与 [0x8000_0000, +1 GiB)，整片放开。
     * 编码 pmpaddr = (base >> 2) | (size/8 - 1)，两条的 base/size 都按这个算 */
    csr_write(0x3B0, 0x07FFFFFFUL);           /* base 0,          1 GiB */
    csr_write(0x3B1, 0x27FFFFFFUL);           /* base 0x8000_0000, 1 GiB */
    csr_write(0x3A0, 0x1F1FUL);

    /* 委派：同步异常给 S，但 S 自己的环境调用留在 M（那是 SBI 的入口）；
     * S 级三类中断给 S */
    csr_write(0x302, 0xF1FFUL);
    csr_write(0x303, 0x222UL);

    /* Sstc 两道门：menvcfg.STCE 与 mcounteren.CY|TM|IR */
    csr_write(0x306, 0x7UL);
    csr_set(0x30A, 1UL << 63);

    /* 陷入向量与 M 级中断：只留软件中断，IPI 转发用 */
    csr_write(0x305, (ulong)trap_entry);
    csr_write(0x304, 1UL << 3);

    /* 进监督级：MPP=S、MPIE=1 */
    ulong ms = csr_read(0x300);
    ms = (ms & ~(3UL << 11)) | (1UL << 11) | (1UL << 7);
    csr_write(0x300, ms);

    /* 设备树：宿主把它放在约定地址，魔数对才递给下一级（大端魔数的
     * 小端视图是 0xEDFE0DD0），否则 a1 置零——负载自己会走无树路径 */
    ulong dtb = 0;
    if (*(volatile uint32_t *)0x80100000UL == 0xEDFE0DD0UL)
        dtb = 0x80100000UL;

#ifdef SBI_JUMP_KERNEL
    /* 内核启动变体：按 Linux 启动约定交给 0x8020_0000 的下一级
     * （U-Boot / 内核镜像），a0=hartid、a1=DTB。树必须有效——
     * U-Boot 要靠它找设备，没有树就不该进这个变体 */
    csr_write(0x341, 0x80200000UL);
    asm volatile("mv a0, zero\n\tmv a1, %0\n\tmv a2, zero" :: "r"(dtb));
#else
    csr_write(0x341, (ulong)payload_main);
    asm volatile("mv a0, zero\n\tmv a1, %0\n\tmv a2, zero" :: "r"(dtb));
#endif
    asm volatile("mret");
    __builtin_unreachable();
}

#ifdef SBI_JUMP_KERNEL
/* 内核变体没有监督级负载：交接之前 S 级陷入不该发生，发生了就停机 */
ulong s_trap_handler(ulong *f) {
    (void)f;
    for (;;)
        asm volatile("wfi");
    return 0;
}
#endif

/* ---- 环境调用分派 -------------------------------------------------------- */

/* v0.1 遗留接口：earlycon 与简单负载走这里（a7 直接是功能号）。
 * 契约只许碰 a0——a1 是调用者的活值，写了会毁掉调用方的现场 */
static ulong sbi_legacy(ulong fid, ulong arg) {
    switch (fid) {
    case 0: /* set_timer */
        csr_write(0x14D, arg);
        return SBI_OK;
    case 1: /* console_putchar */
        uart_putc((char)arg);
        return SBI_OK;
    case 2: /* console_getchar */
        if ((*(volatile uint8_t *)(UART_BASE + 5) & 0x01) != 0)
            return *(volatile uint8_t *)UART_BASE;
        return SBI_ERR_FAILED;
    case 4: /* send_ipi */
        *(volatile uint32_t *)MSIP_REG = 1;
        return SBI_OK;
    default:
        return SBI_ERR_NOT_SUPPORTED;
    }
}

static ulong sbi_dispatch(ulong eid, ulong fid, ulong arg, ulong *val) {
    *val = 0;
    switch (eid) {
    case EID_BASE:
        switch (fid) {
        case 0: *val = 2UL << 24; return SBI_OK; /* v2.0 */
        case 1: *val = 0; return SBI_OK;         /* impl id */
        case 2: *val = 1; return SBI_OK;         /* impl version */
        case 3:                                   /* probe */
            if (arg == EID_BASE || arg == EID_TIME || arg == EID_CONSOLE ||
                arg == EID_IPI || arg == EID_SRST)
                return 1;
            return 0;
        default: return SBI_ERR_NOT_SUPPORTED;
        }
    case EID_TIME:
        if (fid == 0) {
            csr_write(0x14D, arg); /* stimecmp：Sstc 已开门，S 级直接见 STIP */
            return SBI_OK;
        }
        return SBI_ERR_NOT_SUPPORTED;
    case EID_CONSOLE:
        switch (fid) {
        case 0: /* write */
            uart_putc((char)arg);
            return SBI_OK;
        case 1: { /* read */
            if ((*(volatile uint8_t *)(UART_BASE + 5) & 0x01) != 0) {
                *val = *(volatile uint8_t *)UART_BASE;
                return SBI_OK;
            }
            return SBI_ERR_FAILED;
        }
        default: return SBI_ERR_NOT_SUPPORTED;
        }
    case EID_IPI:
        if (fid == 0) {
            /* 单 hart：掩码简单化，直接敲本 hart 的 msip */
            *(volatile uint32_t *)MSIP_REG = 1;
            return SBI_OK;
        }
        return SBI_ERR_NOT_SUPPORTED;
    case EID_SRST:
        if (fid == 0) {
            /* 测试台没有关机总线：打上标记后停机等宿主 */
            uart_putc('X');
            for (;;)
                asm volatile("wfi");
        }
        return SBI_ERR_NOT_SUPPORTED;
    default:
        return SBI_ERR_NOT_SUPPORTED;
    }
}

/* 陷入处理器：机器级软件中断是 IPI 的转发站——清掉 msip 源，
 * 把挂起位挪到 S 级；环境调用按 SBI 分派并推进 mepc。 */
ulong sbi_trap(ulong *f) {
    ulong mcause = csr_read(0x342);

    if (mcause >> 63) {
        if ((mcause & 0xF) == 3) { /* MSIP */
            *(volatile uint32_t *)MSIP_REG = 0;
            csr_set(0x344, 2); /* mip.SSIP：S 级软件中断 */
        }
        return 0; /* 中断不改 mepc */
    }

    ulong cause = mcause & 0xFFFF;
    if (cause == 8 || cause == 9 || cause == 11) {
#ifdef SBI_JUMP_KERNEL
        /* 调试：ecall 打 eid 低半字节，观察 U-Boot 挂前最后的服务请求 */
        uart_putc((char)('0' + (char)(f[F_A7] & 0xF)));
#endif
        if (f[F_A7] < 0x10) {
            /* v0.1 遗留：契约只碰 a0；写 a1 会冲掉调用者的活值 */
            f[F_A0] = sbi_legacy(f[F_A7], f[F_A0]);
        } else {
            ulong val = 0;
            ulong err = sbi_dispatch(f[F_A7], f[F_A6], f[F_A0], &val);
            f[F_A0] = (ulong)err;
            f[F_A1] = val;
        }
        return csr_read(0x341) + 4;
    }

    /* 其它异常：测试台没有可恢复的策略，停车等宿主 */
    uart_putc('!');
    for (;;)
        asm volatile("wfi");
}
