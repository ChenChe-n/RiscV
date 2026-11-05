// virtio-mmio 裸机驱动：用真实指令走完握手、建环、读 / 写 / flush 与中断，
// 结果写进固定字。宿主在扇区 5 预置 pattern，校验读回；写扇区 7 后由宿主查背板。

#include <stdint.h>

typedef unsigned int       u32;
typedef unsigned short     u16;
typedef unsigned char      u8;
typedef unsigned long long u64;

#define MMIO   0x10000000u
#define REG(o) (*(volatile u32 *)(MMIO + (o)))
#define CAP64  (*(volatile u64 *)(MMIO + 0x100))

#define DESC   0x81000000u
#define AVAIL  0x81001000u
#define USED   0x81002000u
#define HDR    0x81003000u
#define DATA   0x81004000u
#define STAT   0x81005000u
#define RESULT 0x82000000u

static volatile int irq_seen;

__attribute__((interrupt("machine"))) void trap_entry(void) {
    irq_seen = 1;
    REG(0x064) = 1; // InterruptAck：清掉 used-ring 通知位，中断线随之落下
}

static void fail(u32 code) {
    REG(0x070) = 1u << 7; // FAILED
    *(volatile u32 *)RESULT = 0xC0DE0000u | code;
    __asm__ volatile("j _stop");
    for (;;)
        ;
}

struct desc_s {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

static void put_desc(int i, u64 addr, u32 len, u16 flags, u16 next) {
    volatile struct desc_s *d = (volatile struct desc_s *)(DESC + 16u * i);
    d->addr = addr;
    d->len  = len;
    d->flags = flags;
    d->next = next;
}

static void submit(u16 head) {
    volatile u16 *avail_idx = (volatile u16 *)(AVAIL + 2);
    volatile u16 *ring      = (volatile u16 *)(AVAIL + 4);
    u16           n         = *avail_idx;
    ring[n & 7]             = head;
    *avail_idx              = (u16)(n + 1);
    REG(0x050)              = 0; // QueueNotify
}

static void wait_used(u16 expect, u32 why) {
    volatile u16 *used_idx = (volatile u16 *)(USED + 2);
    for (u32 guard = 0; *used_idx != expect; ++guard)
        if (guard > 8000000u)
            fail(why);
}

void main(void) {
    // ---- 识别 ----
    if (REG(0x000) != 0x74726976u || REG(0x004) != 2u || REG(0x008) != 2u)
        fail(1);

    // ---- 握手：只协商 VERSION_1 ----
    REG(0x070) = 1u;
    REG(0x070) = 1u | 2u;
    REG(0x014) = 0;
    u32 f0 = REG(0x010);
    REG(0x014) = 1;
    u32 f1 = REG(0x010);
    if (f0 != 0u || f1 != 1u)
        fail(2);
    REG(0x024) = 1;
    REG(0x020) = 1u; // VERSION_1 在高半
    REG(0x024) = 0;
    REG(0x020) = f0;
    REG(0x070) = 1u | 2u | 8u; // FEATURES_OK
    if (REG(0x070) & (1u << 7))
        fail(3);
    if (CAP64 < 8u)
        fail(4);

    // ---- 建环 ----
    REG(0x030) = 0;
    if (REG(0x034) < 8u)
        fail(5);
    REG(0x038) = 8u;
    REG(0x080) = DESC;
    REG(0x084) = 0;
    REG(0x090) = AVAIL;
    REG(0x094) = 0;
    REG(0x0a0) = USED;
    REG(0x0a4) = 0;
    REG(0x044) = 1;
    REG(0x070) = 1u | 2u | 8u | 4u; // DRIVER_OK

    // ---- 开中断：mtvec 指向处理函数，MEIE + MIE ----
    __asm__ volatile("la t0, trap_entry \n\t csrw mtvec, t0");
    __asm__ volatile("li t0, 1<<11 \n\t csrw mie, t0");
    __asm__ volatile("csrsi mstatus, 0x8");

    // ---- 读扇区 5：宿主预置了 pattern byte(i) = i*7+5 ----
    *(volatile u32 *)(HDR + 0) = 0; // T_IN
    *(volatile u32 *)(HDR + 4) = 0;
    *(volatile u64 *)(HDR + 8) = 5;
    put_desc(0, HDR, 16, 1, 1);           // 头，NEXT
    put_desc(1, DATA, 512, 1 | 2, 2);     // 数据，NEXT|WRITE
    put_desc(2, STAT, 1, 2, 0);           // 状态，WRITE
    *(volatile u16 *)(AVAIL + 0) = 0;
    *(volatile u16 *)(USED + 2)  = 0;
    irq_seen = 0;
    submit(0);
    wait_used(1, 8);
    if (!irq_seen)
        fail(9); // 完成通知必须走中断，轮询只是兜底
    if (*(volatile u8 *)STAT != 0)
        fail(10);
    for (u32 i = 0; i < 512; ++i)
        if (((volatile u8 *)DATA)[i] != (u8)(i * 7u + 5u))
            fail(11);

    // ---- 写扇区 7：pattern byte(i) = i*11+7，宿主稍后查背板 ----
    for (u32 i = 0; i < 512; ++i)
        ((volatile u8 *)DATA)[i] = (u8)(i * 11u + 7u);
    *(volatile u32 *)(HDR + 0) = 1; // T_OUT
    *(volatile u32 *)(HDR + 4) = 0;
    *(volatile u64 *)(HDR + 8) = 7;
    put_desc(3, HDR, 16, 1, 4);           // 头，NEXT
    put_desc(4, DATA, 512, 1, 5);         // 数据，NEXT（设备读，不带 WRITE）
    put_desc(5, STAT, 1, 2, 0);           // 状态，WRITE
    submit(3);
    wait_used(2, 12);
    if (*(volatile u8 *)STAT != 0)
        fail(13);

    // ---- flush：头 + 状态，无数据 ----
    *(volatile u32 *)(HDR + 0) = 4; // T_FLUSH
    *(volatile u32 *)(HDR + 4) = 0;
    *(volatile u64 *)(HDR + 8) = 0;
    put_desc(6, HDR, 16, 1, 7);
    put_desc(7, STAT, 1, 2, 0);
    submit(6);
    wait_used(3, 14);
    if (*(volatile u8 *)STAT != 0)
        fail(15);

    *(volatile u32 *)RESULT = 0xC0DE600Du;
    __asm__ volatile("j _stop");
    for (;;)
        ;
}

__asm__(".globl _start \n\t"
        "_start: \n\t"
        "  la sp, _stack_top \n\t"
        "  j main");
__asm__(".globl _stop \n\t"
        "_stop: j _stop");
