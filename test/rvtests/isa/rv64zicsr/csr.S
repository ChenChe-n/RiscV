# Zicsr 六条指令的差分用例（RV64）。
#
# 与 rv32 版本的区别：观察值按 64 位存，且刻意用满 64 位的值确认 CSR 不被截断。
# mstatus 不测：RV64 的 UXL / SXL 是只读非零字段，cvm 没有建模，两边必然不同。

#include "riscv_test.h"

RVTEST_RV64U
RVTEST_CODE_BEGIN

        la      s0, results

# 1) mscratch 保存完整 64 位
        li      t0, 0x0123456789abcdef
        csrrw   x0, mscratch, t0
        csrrs   t1, mscratch, x0
        sd      t1, 0(s0)

# 2) csrrw 同时把旧值交给 rd
        li      t0, 0xffffffffffffffff
        csrrw   t1, mscratch, t0
        sd      t1, 8(s0)

# 3) csrrs 置位、csrrc 清位，都返回旧值
        li      t0, 0x0f0f0f0f0f0f0f0f
        csrrw   x0, mscratch, t0
        li      t0, 0x00ff00ff00ff00ff
        csrrs   t1, mscratch, t0
        sd      t1, 16(s0)
        csrrc   t1, mscratch, t0
        sd      t1, 24(s0)
        csrrs   t2, mscratch, x0
        sd      t2, 32(s0)

# 4) 源为 x0 时 csrrs / csrrc 整条不写
        csrrs   x0, mscratch, x0
        csrrc   x0, mscratch, x0
        csrrs   t1, mscratch, x0
        sd      t1, 40(s0)

# 5) 立即数版：源是 inst[19:15] 的 5 位零扩展，只影响低 5 位
        csrrwi  t1, mscratch, 31
        sd      t1, 48(s0)
        csrrsi  x0, mscratch, 0
        csrrsi  t2, mscratch, 0
        sd      t2, 56(s0)
        csrrwi  x0, mscratch, 3
        csrrsi  x0, mscratch, 28
        csrrsi  t2, mscratch, 0
        sd      t2, 64(s0)
        csrrci  x0, mscratch, 24
        csrrci  t2, mscratch, 0
        sd      t2, 72(s0)

# 6) mtvec：direct 与 vectored 两种模式原样保留
        li      t0, 0x100
        csrrw   x0, mtvec, t0
        csrrs   t1, mtvec, x0
        sd      t1, 80(s0)
        li      t0, 0x101
        csrrw   x0, mtvec, t0
        csrrs   t1, mtvec, x0
        sd      t1, 88(s0)

# 7) mepc：bit0 按规范恒 0（qemu 7.2 写入时不强制，故此处给偶数），
#    bit1 = 1 用来验证 IALIGN=16 时可写
        li      t0, 0xfffe
        csrrw   x0, mepc, t0
        csrrs   t1, mepc, x0
        sd      t1, 96(s0)

# 8) mcause / mtval 直存，含最高位（Interrupt）
        li      t0, 0x8000000000000007
        csrrw   x0, mcause, t0
        csrrs   t1, mcause, x0
        sd      t1, 104(s0)
        li      t0, 0x8000123400000000
        csrrw   x0, mtval, t0
        csrrs   t1, mtval, x0
        sd      t1, 112(s0)

        RVTEST_PASS

RVTEST_CODE_END

RVTEST_DATA_BEGIN
        .align  4
results:
        .space  128
RVTEST_DATA_END
