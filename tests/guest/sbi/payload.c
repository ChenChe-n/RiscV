/* 监督级负载：SBI 服务的异步串口验收 + Linux 适配路径。
 *
 * 进来时 SBI 已布好 PMP、委派与 Sstc 门，a0 = hartid、a1 = DTB。
 * a1 里有设备树时走 Linux 适配路径：解析 FDT 发现串口与时间基准，
 * 用发现的地址做 earlycon 式输出——内核第一条打印要走的路。
 * 没有树时走串口验收：开 PLIC 的 S context 与串口接收中断，
 * 请 SBI 设一枚 2 ms 的定时器，WFI 等中断——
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

/* ---- FDT 最小遍历：只认 BEGIN_NODE / END_NODE / PROP / END -------------- */

static uint32_t be32at(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

/// 遍历结构块：抓 ns16550a 节点的 reg 基址与 cpus 的 timebase-frequency。
/// 同一节点的 compatible 与 reg 先来后到，用标志在 END_NODE 处配对
static void fdt_discover(ulong dtb, ulong *uart_out, ulong *tb_out) {
    const uint8_t *b = (const uint8_t *)dtb;
    if (be32at(b) != 0xD00DFEEDu) {
        puts_legacy("dtb bad\n");
        return;
    }
    const uint8_t *st = b + be32at(b + 8);
    const uint8_t *ss = b + be32at(b + 12);

    const uint8_t *p = st;
    int      depth = 0;
    int      in_cpus = 0;
    int      uart_node = 0;
    uint32_t reg_cells[4] = {0, 0, 0, 0};
    char     name[64];

    for (;;) {
        uint32_t tok = be32at(p);
        p += 4;
        if (tok == 1) { /* BEGIN_NODE */
            int n = 0;
            while (*p) {
                if (n < (int)sizeof(name) - 1)
                    name[n++] = (char)*p;
                ++p;
            }
            ++p;
            while ((ulong)p % 4)
                ++p;
            ++depth;
            /* 根节点占第 1 层，cpus 在第 2 层 */
            in_cpus = (depth == 2 && n == 4 && name[0] == 'c' && name[1] == 'p' &&
                       name[2] == 'u' && name[3] == 's');
            uart_node = 0;
            for (int i = 0; i < 4; ++i)
                reg_cells[i] = 0;
        } else if (tok == 2) { /* END_NODE */
            if (uart_node && *uart_out == 0)
                *uart_out = ((ulong)reg_cells[0] << 32) | reg_cells[1];
            --depth;
        } else if (tok == 3) { /* PROP */
            uint32_t len = be32at(p);
            p += 4;
            const char *pn = (const char *)(ss + be32at(p));
            p += 4;
            const uint8_t *val = p;
            p += len;
            while ((ulong)p % 4)
                ++p;
            if (str_eq(pn, "compatible") && len >= 8 && val[0] == 'n' && val[1] == 's' &&
                val[2] == '1' && val[3] == '6')
                uart_node = 1;
            if (str_eq(pn, "reg") && len >= 16)
                for (int i = 0; i < 4; ++i)
                    reg_cells[i] = be32at(val + 4 * i);
            if (in_cpus && str_eq(pn, "timebase-frequency") && len >= 4)
                *tb_out = be32at(val);
        } else if (tok == 9) { /* END */
            return;
        } else if (tok != 4) { /* NOP 之外的未知 token：树坏了 */
            puts_legacy("dtb walk fail\n");
            return;
        }
    }
}

static void puts_hex(ulong v) {
    for (int i = 60; i >= 0; i -= 4) {
        char d = (char)((v >> i) & 0xF);
        putchar_legacy(d < 10 ? '0' + d : 'a' + d - 10);
    }
}

static void puts_dec(ulong v) {
    char buf[20];
    int  n = 0;
    do {
        buf[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        putchar_legacy(buf[--n]);
}

/* Linux 适配路径：按内核的方式从设备树发现设备，再用发现的地址
 * 做 earlycon 式输出——地址来自树而不是写死 */
static void linux_path(ulong dtb) {
    ulong uart = 0, tb = 0;
    fdt_discover(dtb, &uart, &tb);
    if (uart == 0) {
        puts_legacy("dtb: uart not found\n");
        return;
    }
    puts_legacy("uart=");
    puts_hex(uart);
    puts_legacy("\ntb=");
    puts_dec(tb);
    puts_legacy("\n");
    *(volatile uint8_t *)uart = 'L'; /* earlycon：发现的基址直写 THR */
}

void payload_main(ulong hartid, ulong dtb) {
    (void)hartid;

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

    /* a1 里有设备树：走 Linux 适配路径——发现设备、earlycon、收工。
     * 树在就到此为止，串口验收走无树的那份配置 */
    if (dtb != 0) {
        linux_path(dtb);
        asm volatile("li gp, 1\n\t"
                     "la t0, test_end\n\t"
                     "jr t0");
        __builtin_unreachable();
    }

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
