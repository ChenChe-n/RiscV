# SBI 的机器模式入口与两级陷入帧。
#
# 栈的约定：mscratch 恒存内核栈顶（_stack_top），机器陷入帧打在它下面
# 256 字节里；主栈从更低处（_stack_top - 16 KiB）向下跌，两者不撞。
# 监督级陷入直接压负载自己的栈，不换栈。
#
# 帧布局（单位 8 字节）：0 号是陷入前的 sp，1..31 是 x1–x31
# （ra gp tp t0-t6 a0-a7 s0-s11 t3-t6）。C 处理器按下标取参数寄存器。

    .section .text.init
    .globl _start
_start:
    la      t0, _stack_top
    csrw    mscratch, t0            # 机器陷入帧的顶部
    li      t1, 0x4000
    sub     sp, t0, t1              # 主栈：让出顶部 16 KiB 给陷入帧
    la      t0, _bss_start
    la      t1, _end
1:  bgeu    t0, t1, 2f              # bss 清零：没人替 freestanding 做这件事
    sd      zero, 0(t0)
    addi    t0, t0, 8
    j       1b
2:  call    sbi_main
3:  wfi                             # sbi_main 不返回；到这儿就是失控
    j       3b

# ---- 机器模式陷入帧 --------------------------------------------------------
    .align 2
    .globl trap_entry
trap_entry:
    csrrw   sp, mscratch, sp        # 换内核栈，原级 sp 存进 mscratch
    addi    sp, sp, -256
    sd      ra,  8(sp)
    sd      gp, 16(sp)
    sd      tp, 24(sp)
    sd      t0, 32(sp)
    sd      t1, 40(sp)
    sd      t2, 48(sp)
    sd      s0, 56(sp)
    sd      s1, 64(sp)
    sd      a0, 72(sp)
    sd      a1, 80(sp)
    sd      a2, 88(sp)
    sd      a3, 96(sp)
    sd      a4, 104(sp)
    sd      a5, 112(sp)
    sd      a6, 120(sp)
    sd      a7, 128(sp)
    sd      s2, 136(sp)
    sd      s3, 144(sp)
    sd      s4, 152(sp)
    sd      s5, 160(sp)
    sd      s6, 168(sp)
    sd      s7, 176(sp)
    sd      s8, 184(sp)
    sd      s9, 192(sp)
    sd      s10, 200(sp)
    sd      s11, 208(sp)
    sd      t3, 216(sp)
    sd      t4, 224(sp)
    sd      t5, 232(sp)
    sd      t6, 240(sp)
    csrr    t0, mscratch
    sd      t0, 0(sp)
    mv      a0, sp
    call    sbi_trap
    beqz    a0, 1f                  # 零：mepc 原样（中断）；非零：环境调用推进
    csrw    mepc, a0
1:  ld      t0, 0(sp)
    csrw    mscratch, t0            # 原级 sp 还给 mscratch
    ld      ra,  8(sp)
    ld      gp, 16(sp)
    ld      tp, 24(sp)
    ld      t0, 32(sp)
    ld      t1, 40(sp)
    ld      t2, 48(sp)
    ld      s0, 56(sp)
    ld      s1, 64(sp)
    ld      a0, 72(sp)
    ld      a1, 80(sp)
    ld      a2, 88(sp)
    ld      a3, 96(sp)
    ld      a4, 104(sp)
    ld      a5, 112(sp)
    ld      a6, 120(sp)
    ld      a7, 128(sp)
    ld      s2, 136(sp)
    ld      s3, 144(sp)
    ld      s4, 152(sp)
    ld      s5, 160(sp)
    ld      s6, 168(sp)
    ld      s7, 176(sp)
    ld      s8, 184(sp)
    ld      s9, 192(sp)
    ld      s10, 200(sp)
    ld      s11, 208(sp)
    ld      t3, 216(sp)
    ld      t4, 224(sp)
    ld      t5, 232(sp)
    ld      t6, 240(sp)
    addi    sp, sp, 256
    csrrw   sp, mscratch, sp        # 换回原级栈
    mret

# ---- 监督级陷入帧 ----------------------------------------------------------
    .align 2
    .globl s_trap_entry
s_trap_entry:
    addi    sp, sp, -256
    sd      ra,  8(sp)
    sd      gp, 16(sp)
    sd      tp, 24(sp)
    sd      t0, 32(sp)
    sd      t1, 40(sp)
    sd      t2, 48(sp)
    sd      s0, 56(sp)
    sd      s1, 64(sp)
    sd      a0, 72(sp)
    sd      a1, 80(sp)
    sd      a2, 88(sp)
    sd      a3, 96(sp)
    sd      a4, 104(sp)
    sd      a5, 112(sp)
    sd      a6, 120(sp)
    sd      a7, 128(sp)
    sd      s2, 136(sp)
    sd      s3, 144(sp)
    sd      s4, 152(sp)
    sd      s5, 160(sp)
    sd      s6, 168(sp)
    sd      s7, 176(sp)
    sd      s8, 184(sp)
    sd      s9, 192(sp)
    sd      s10, 200(sp)
    sd      s11, 208(sp)
    sd      t3, 216(sp)
    sd      t4, 224(sp)
    sd      t5, 232(sp)
    sd      t6, 240(sp)
    mv      a0, sp
    call    s_trap_handler
    beqz    a0, 1f
    csrw    sepc, a0
1:  ld      ra,  8(sp)
    ld      gp, 16(sp)
    ld      tp, 24(sp)
    ld      t0, 32(sp)
    ld      t1, 40(sp)
    ld      t2, 48(sp)
    ld      s0, 56(sp)
    ld      s1, 64(sp)
    ld      a0, 72(sp)
    ld      a1, 80(sp)
    ld      a2, 88(sp)
    ld      a3, 96(sp)
    ld      a4, 104(sp)
    ld      a5, 112(sp)
    ld      a6, 120(sp)
    ld      a7, 128(sp)
    ld      s2, 136(sp)
    ld      s3, 144(sp)
    ld      s4, 152(sp)
    ld      s5, 160(sp)
    ld      s6, 168(sp)
    ld      s7, 176(sp)
    ld      s8, 184(sp)
    ld      s9, 192(sp)
    ld      s10, 200(sp)
    ld      s11, 208(sp)
    ld      t3, 216(sp)
    ld      t4, 224(sp)
    ld      t5, 232(sp)
    ld      t6, 240(sp)
    addi    sp, sp, 256
    sret

# ---- 停表点 ----------------------------------------------------------------
# 负载收尾跳进来：宿主以 pc == test_end 停表并读 gp 验收
    .globl test_end
test_end:
    wfi
    j       test_end
