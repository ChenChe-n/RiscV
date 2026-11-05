/* 监督级负载：SBI 服务的异步串口验收。
 *
 * 进来时 SBI 已布好 PMP、委派与 Sstc 门，a0 = hartid、a1 = DTB。
 * 负载只做四件事：经 SBI 打横幅并探测版本；开 PLIC 的 S context 与
 * 串口接收中断；请 SBI 设一枚 2 ms 的定时器；然后 WFI 等中断——
 * 之后的一切都由中断驱动：SEI 认领回显字符，STI 打 'T'，
 * SSI（SBI 从 msip 转发来的 IPI）打 'I'。收到 'q' 收尾。
 *
 * 宿主在负载 WFI 时注入字符，这正是「异步」要验的路径：
 * 设备事件、唤醒、认领、回显之间没有任何轮询。 */

#include <stdint.h>

typedef unsigned long ulong;

#define UART_BASE   0x10010000UL
#define PLIC_BASE   0x0C000000UL
#define PLIC_PRIO1  (PLIC_BASE + 4)          /* 源 1 = 串口 */
#define PLIC_S_ENABLE (PLIC_BASE + 0x2080)   /* S context 的使能位图 */
#define PLIC_S_THRESH (PLIC_BASE + 0x201000)
#define PLIC_S_CLAIM  (PLIC_BASE + 0x201004)

#define EID_BASE    0x10UL
#define EID_TIME    0x54494D45UL
#define EID_IPI     0x735049UL

#define csr_read(csr) ({ ulong v__; asm volatile("csrr %0, " #csr : "=r"(v__)); v__; })
#define csr_write(csr, v__) asm volatile("csrw " #csr ", %0" :: "r"(v__))
#define csr_set(csr, v__)   asm volatile("csrs " #csr ", %0" :: "r"(v__))
#define csr_clear(csr, v__) asm volatile("csrc " #csr ", %0" :: "r"(v__))

extern void s_trap_entry(void);
extern void test_end(void);

static volatile int done = 0;
static volatile int timer_seen = 0;

/* SBI 调用：EID 在 a7、FID 在 a6，返回 a0 = 错误、a1 = 值 */
static ulong sbi_call(ulong eid, ulong fid, ulong arg, ulong *val) {
    register ulong a0 asm("a0") = arg;
    register ulong a1 asm("a1") = 0;
    register ulong a6 asm("a6") = fid;
    register ulong a7 asm("a7") = eid;
    asm volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    if (val)
        *val = a1;
    return a0;
}

static void putchar_legacy(char ch) {
    register ulong a0 asm("a0") = (ulong)(uint8_t)ch;
    register ulong a7 asm("a7") = 1;
    asm volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
}

static void puts_legacy(const char *s) {
    while (*s)
        putchar_legacy(*s++);
}

/* 监督级陷入：定时器打点、串口认领回显、S 级软件中断打 'I'。
 * 同步异常不该发生——打 'E' 停车，宿主一眼就能看到。 */
ulong s_trap_handler(ulong *f) {
    (void)f;
    ulong scause = csr_read(0x142);

    if (scause >> 63) {
        switch (scause & 0x3F) {
        case 5: /* STI：SBI 设的定时器到点 */
            if (!timer_seen) {
                timer_seen = 1;
                putchar_legacy('T');
            }
            csr_write(0x14D, csr_read(0xC01) + 1000000); /* 重装，只打一次 */
            break;
        case 9: { /* SEI：PLIC 认领——串口收包就走这条 */
            uint32_t id = *(volatile uint32_t *)PLIC_S_CLAIM;
            if (id == 1) {
                char ch = (char)*(volatile uint8_t *)UART_BASE;
                putchar_legacy(ch);
                if (ch == 'q')
                    done = 1;
            }
            if (id != 0)
                *(volatile uint32_t *)PLIC_S_CLAIM = id; /* complete */
            break;
        }
        case 1: /* SSIP：SBI 转发来的 IPI 终点（S 级软件中断的原因号是 1） */
            csr_clear(0x144, 2); /* sip.SSIP */
            putchar_legacy('I');
            break;
        default:
            break;
        }
        return 0; /* 中断不改 sepc */
    }

    putchar_legacy('E');
    for (;;)
        asm volatile("wfi");
}

void payload_main(ulong hartid, ulong dtb) {
    (void)hartid;
    (void)dtb;

    /* 先有向量再开中断：S 级陷入不能落在零地址 */
    csr_write(0x105, (ulong)s_trap_entry);

    /* 串口收包走 PLIC 的 S context：优先级、使能、阈值全开 */
    *(volatile uint32_t *)PLIC_PRIO1 = 1;
    *(volatile uint32_t *)PLIC_S_ENABLE = 2;   /* 位 1 = 源 1 */
    *(volatile uint32_t *)PLIC_S_THRESH = 0;
    *(volatile uint8_t *)(UART_BASE + 1) = 0x1; /* IER.RX */

    /* S 级中断使能：SEIE、STIE、SSIE，再开全局位 */
    csr_set(0x104, (1UL << 9) | (1UL << 5) | (1UL << 1));
    csr_set(0x100, 1UL << 1); /* sstatus.SIE */

    puts_legacy("sbi-payload ready\n");

    /* BASE 探测：规格版本应是 2.x */
    ulong ver = 0;
    sbi_call(EID_BASE, 0, 0, &ver);
    puts_legacy("v");
    putchar_legacy((char)('0' + (char)((ver >> 24) & 0xF)));
    putchar_legacy('\n');

    /* IPI 链路：SBI 敲 msip → 机器级收下 → 转成 SSIP → 这里打 'I' */
    sbi_call(EID_IPI, 0, 0, 0);

    /* 定时器：交给 SBI，2 ms 后 STI 打 'T'，时间走的是平台时基 */
    sbi_call(EID_TIME, 0, csr_read(0xC01) + 2000, 0);

    while (!done)
        asm volatile("wfi");

    /* 验收约定：gp = 1 后停在 test_end，宿主停表读 gp */
    asm volatile("li gp, 1\n\t"
                 "la t0, test_end\n\t"
                 "jr t0");
    __builtin_unreachable();
}
