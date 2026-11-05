/* 两种机器跑同一段程序：静态数组做筛，找到的质数按序写入固定物理地址。
 *
 * 只用加法与访存：rv32i 没有 M 扩展，混进乘除会让一边落到软除法上，
 * 比的就不是指令循环了。埃氏筛恰好只需要 p+p 与 j+=p。
 *
 * 结束不用 ecall：纯机器模式与三级特权两种配置对 ecall 的交付路径不同，
 * 统一落进一个全局死循环，由驱动认符号地址停表。
 */

typedef unsigned int  u32;
typedef unsigned char u8;

#define LIMIT      (1u << 24)      /* 筛 [2, LIMIT] */
#define SQRT_LIM   4096u           /* sqrt(LIMIT) 恰为 4096，外层只走到这里 */
#define OUT_BASE   0x82000000u     /* 固定输出区 */
#define COUNT_SLOT 1500000u        /* 输出区里放个数的槽位，远在质数之后 */
#define STACK_TOP  0x83FF8000u

static u8 sieve[LIMIT + 1];

/* 裸机没有 libc；编译器把大循环折成 memset 调用时得有符号可链 */
__attribute__((used)) void *memset(void *dst, int c, unsigned n) {
    u8 *p = (u8 *)dst;
    while (n-- != 0u)
        *p++ = (u8)c;
    return dst;
}

/* 供裸汇编的 _start 调用，必须保留符号，不能 static */
void run(void) {
    u32 *out   = (u32 *)OUT_BASE;
    u32  count = 0;

    for (u32 p = 2; p <= SQRT_LIM; p++) {
        if (sieve[p] != 0u)
            continue;
        for (u32 j = p + p; j <= LIMIT; j += p)
            sieve[j] = 1;
    }
    for (u32 i = 2; i <= LIMIT; i++)
        if (sieve[i] == 0u)
            out[count++] = i;
    out[COUNT_SLOT] = count;
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile("la   sp, _stack_top\n\t"
                     "call run\n\t"
                     "j    _stop");
}

/* 驱动按这个符号停表；死循环本身也是结果的一部分：跑不到它就是没跑完 */
__asm__(".globl _stop\n\t"
        "_stop: j _stop");
