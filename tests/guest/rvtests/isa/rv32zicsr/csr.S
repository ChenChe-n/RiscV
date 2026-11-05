# Zicsr 六条指令的差分用例（RV32）。
#
# 程序把每个观察值写进 results 缓冲区，cvm 与 qemu 各跑一遍后逐字节比对，
# 因此这里不写期望值——参考值由 qemu 现场产生，cvm 只需与之一致。

#include "riscv_test.h"

RVTEST_RV32U
RVTEST_CODE_BEGIN

        la      s0, results

# 1) mscratch 是纯读写寄存器
        li      t0, 0x12345678
        csrrw   x0, mscratch, t0
        csrrs   t1, mscratch, x0
        sw      t1, 0(s0)

# 2) csrrw 同时把旧值交给 rd
        li      t0, 0xa5a5a5a5
        csrrw   t1, mscratch, t0
        sw      t1, 4(s0)

# 3) csrrs 置位、csrrc 清位，都返回旧值
        li      t0, 0x0f0f0f0f
        csrrw   x0, mscratch, t0
        li      t0, 0x00ff00ff
        csrrs   t1, mscratch, t0
        sw      t1, 8(s0)
        csrrc   t1, mscratch, t0
        sw      t1, 12(s0)
        csrrs   t2, mscratch, x0
        sw      t2, 16(s0)

# 4) 源为 x0 时 csrrs / csrrc 整条不写
        csrrs   x0, mscratch, x0
        csrrc   x0, mscratch, x0
        csrrs   t1, mscratch, x0
        sw      t1, 20(s0)

# 5) 立即数版：源是 inst[19:15] 的 5 位零扩展
        csrrwi  t1, mscratch, 31
        sw      t1, 24(s0)
        csrrsi  x0, mscratch, 0
        csrrsi  t2, mscratch, 0
        sw      t2, 28(s0)
        csrrwi  x0, mscratch, 3
        csrrsi  x0, mscratch, 28
        csrrsi  t2, mscratch, 0
        sw      t2, 32(s0)
        csrrci  x0, mscratch, 24
        csrrci  t2, mscratch, 0
        sw      t2, 36(s0)

# 6) mtvec：direct 与 vectored 两种模式原样保留
        li      t0, 0x100
        csrrw   x0, mtvec, t0
        csrrs   t1, mtvec, x0
        sw      t1, 40(s0)
        li      t0, 0x101
        csrrw   x0, mtvec, t0
        csrrs   t1, mtvec, x0
        sw      t1, 44(s0)

# 7) mepc：bit0 按规范恒 0（qemu 7.2 写入时不强制，故此处给偶数），
#    bit1 = 1 用来验证 IALIGN=16 时可写
        li      t0, 0xfffe
        csrrw   x0, mepc, t0
        csrrs   t1, mepc, x0
        sw      t1, 48(s0)

# 8) mcause / mtval 直存
        li      t0, 0x80000007
        csrrw   x0, mcause, t0
        csrrs   t1, mcause, x0
        sw      t1, 52(s0)
        li      t0, 0x80001234
        csrrw   x0, mtval, t0
        csrrs   t1, mtval, x0
        sw      t1, 56(s0)

# 9) mstatus：只放开 MIE / MPIE / MPP
        li      t0, 0x1888
        csrrw   x0, mstatus, t0
        csrrs   t1, mstatus, x0
        sw      t1, 60(s0)

        RVTEST_PASS

RVTEST_CODE_END

RVTEST_DATA_BEGIN
        .align  4
results:
        .space  64
RVTEST_DATA_END
