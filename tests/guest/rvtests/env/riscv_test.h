// See LICENSE for license details.
//
// riscv-tests 物理内存（p 系列）运行环境，针对 cvm 当前能力裁剪。
//
// 与上游同名文件的差别只有两处，都在启动与结束的骨架上：
//   一是复位序列不碰陷入与保护相关的寄存器——两边都还没有特权级；
//   二是结束方式改为跳到末尾的停靠点自旋，因为本库的环境调用会抛异常，
//   测试骨架没有陷入处理，无法靠它退出。
//
// 浮点套件的浮点使能序列必须保留：参照用的系统模拟器复位时浮点状态是关闭的，
// 不打开的话第一条浮点指令就会陷入，两边都到不了停靠点。
//
// 这两处改动不改变任何一条被测指令的语义：测试本体（isa/**/*.S）与
// isa/macros/scalar/test_macros.h 一律取自上游，不做修改。
//
// test_end 被声明为全局符号，两侧的停靠点都由它决定：
//   cvm：pc 落到 test_end 即停；
//   qemu：gdb 在 test_end 下断点，断下后 pmemsave。

#ifndef CVM_RISCV_TESTS_ENV_H
#define CVM_RISCV_TESTS_ENV_H

#include "encoding.h"

/* ------------------------------------------------------------------
 * ISA 标签：init 钩子留空
 * ------------------------------------------------------------------ */
#define RVTEST_RV32U  .macro init; .endm
#define RVTEST_RV64U  .macro init; .endm
#define RVTEST_RV32M  .macro init; .endm
#define RVTEST_RV64M  .macro init; .endm
// 上游 env/p/riscv_test.h 的 RVTEST_FP_ENABLE，供 F/D 套件的 init 钩子调用
#define RVTEST_FP_ENABLE                                                \
  li a0, MSTATUS_FS & (MSTATUS_FS >> 1);                                \
  csrs mstatus, a0;                                                     \
  csrwi fcsr, 0

#define RVTEST_RV32UF .macro init; RVTEST_FP_ENABLE; .endm
#define RVTEST_RV64UF .macro init; RVTEST_FP_ENABLE; .endm
#define RVTEST_RV32UV .macro init; .endm
#define RVTEST_RV64UV .macro init; .endm
#define RVTEST_RV32S  .macro init; .endm
#define RVTEST_RV64S  .macro init; .endm

#define EXTRA_INIT
#define EXTRA_INIT_TIMER
#define EXTRA_DATA

/* ------------------------------------------------------------------
 * 寄存器清零：让两侧的初始状态逐位相同
 * ------------------------------------------------------------------ */
#define INIT_XREG                                                       \
  li x1, 0;                                                             \
  li x2, 0;                                                             \
  li x3, 0;                                                             \
  li x4, 0;                                                             \
  li x5, 0;                                                             \
  li x6, 0;                                                             \
  li x7, 0;                                                             \
  li x8, 0;                                                             \
  li x9, 0;                                                             \
  li x10, 0;                                                            \
  li x11, 0;                                                            \
  li x12, 0;                                                            \
  li x13, 0;                                                            \
  li x14, 0;                                                            \
  li x15, 0;                                                            \
  li x16, 0;                                                            \
  li x17, 0;                                                            \
  li x18, 0;                                                            \
  li x19, 0;                                                            \
  li x20, 0;                                                            \
  li x21, 0;                                                            \
  li x22, 0;                                                            \
  li x23, 0;                                                            \
  li x24, 0;                                                            \
  li x25, 0;                                                            \
  li x26, 0;                                                            \
  li x27, 0;                                                            \
  li x28, 0;                                                            \
  li x29, 0;                                                            \
  li x30, 0;                                                            \
  li x31, 0;

/* 用 slli 的溢出行为反过来识别 xlen，与上游一致 */
#if __riscv_xlen == 64
# define CHECK_XLEN li a0, 1; slli a0, a0, 31; bgez a0, 1f; RVTEST_PASS; 1:
#else
# define CHECK_XLEN li a0, 1; slli a0, a0, 31; bltz a0, 1f; RVTEST_PASS; 1:
#endif

/* ------------------------------------------------------------------
 * 代码段骨架。
 * 挂了 zicsr 的配置（驱动以 CVM_TRAPS 标出）额外装好陷入向量：
 *   环境调用视为测试结束，定义了 mtvec_handler 的用例转交，
 *   其余异常置位 TESTNUM 后落进停靠点——与上游 trap_vector 语义一致。
 * 有 PMP 的配置（CVM_PMP）放开整段物理内存，监督级才跑得起来；
 * 有监督级的配置（CVM_SUPERVISOR）把页错误委派给 stvec_handler。
 * ------------------------------------------------------------------ */
/* 有 zicsr 的配置：装好陷入向量（环境调用=结束，mtvec_handler 转交，
 * 其余异常置位 TESTNUM 后落进停靠点）；有 PMP/监督级的配置再加对应初始化 */
#ifdef CVM_TRAPS
# define RVTEST_TRAP_SETUP                                              \
        csrwi mie, 0;                                                   \
        csrwi medeleg, 0;                                               \
        csrwi mideleg, 0;                                               \
        la t0, trap_vector;                                             \
        csrw mtvec, t0;
#else
# define RVTEST_TRAP_SETUP
#endif

#ifdef CVM_PMP
# define RVTEST_PMP_SETUP                                               \
        la t0, 1f;                                                      \
        csrw mtvec, t0;                                                 \
        li t0, (1 << (31 + (__riscv_xlen / 64) * (53 - 31))) - 1;       \
        csrw pmpaddr0, t0;                                              \
        li t0, (3 << 3) | 0x07;                                         \
        csrw pmpcfg0, t0;                                               \
        .align 2;                                                       \
1:
#else
# define RVTEST_PMP_SETUP
#endif

#ifdef CVM_SUPERVISOR
# define RVTEST_SUPERVISOR_SETUP                                        \
        la t0, stvec_handler;                                           \
        beqz t0, 1f;                                                    \
        csrw stvec, t0;                                                 \
        li t0, (1 << 13) | (1 << 15);                                   \
        csrs medeleg, t0;                                               \
1:
#else
# define RVTEST_SUPERVISOR_SETUP
#endif

#ifdef CVM_TRAPS
# define RVTEST_CODE_BEGIN                                              \
        .section .text.init;                                            \
        .align  6;                                                      \
        .weak stvec_handler;                                            \
        .weak mtvec_handler;                                            \
        .globl _start;                                                  \
_start:                                                                 \
        j reset_vector;                                                 \
        .align 2;                                                       \
trap_vector:                                                            \
        csrr t5, mcause;                                                \
        li t6, CAUSE_USER_ECALL;                                        \
        beq t5, t6, 2f;                                                 \
        li t6, CAUSE_SUPERVISOR_ECALL;                                  \
        beq t5, t6, 2f;                                                 \
        li t6, CAUSE_MACHINE_ECALL;                                     \
        beq t5, t6, 2f;                                                 \
        la t5, mtvec_handler;                                           \
        beqz t5, 1f;                                                    \
        jr t5;                                                          \
1:      ori TESTNUM, TESTNUM, 1337;                                     \
2:      fence;                                                          \
        j test_end;                                                     \
reset_vector:                                                           \
        INIT_XREG;                                                      \
        li TESTNUM, 0;                                                  \
        RVTEST_PMP_SETUP;                                               \
        RVTEST_SUPERVISOR_SETUP;                                        \
        RVTEST_TRAP_SETUP;                                              \
        init;                                                           \
        EXTRA_INIT;                                                     \
        EXTRA_INIT_TIMER;                                               \
        CHECK_XLEN;                                                     \
1:
#else
# define RVTEST_CODE_BEGIN                                              \
        .section .text.init;                                            \
        .align  6;                                                      \
        .globl _start;                                                  \
_start:                                                                 \
        j reset_vector;                                                 \
reset_vector:                                                           \
        INIT_XREG;                                                      \
        li TESTNUM, 0;                                                  \
        init;                                                           \
        EXTRA_INIT;                                                     \
        EXTRA_INIT_TIMER;                                               \
        CHECK_XLEN;                                                     \
1:
#endif

/* 停在原地：两侧都以此为「测试结束」的观察点 */
#define RVTEST_CODE_END                                                 \
        .align 2;                                                       \
        .globl test_end;                                                \
test_end:                                                               \
        j test_end

/* ------------------------------------------------------------------
 * 通过 / 失败：只置 TESTNUM，然后落到 test_end
 *   pass      → TESTNUM = 1
 *   fail(n)   → TESTNUM = (n << 1) | 1
 * ------------------------------------------------------------------ */
#define TESTNUM gp

#define RVTEST_PASS                                                     \
        fence;                                                          \
        li TESTNUM, 1;                                                  \
        j test_end

#define RVTEST_FAIL                                                     \
        fence;                                                          \
1:      beqz TESTNUM, 1b;                                               \
        sll TESTNUM, TESTNUM, 1;                                        \
        or TESTNUM, TESTNUM, 1;                                         \
        j test_end

/* ------------------------------------------------------------------
 * 数据段：tohost 保留（上游约定，便于日后接 qemu semihosting）
 * ------------------------------------------------------------------ */
#define RVTEST_DATA_BEGIN                                               \
        EXTRA_DATA                                                      \
        .pushsection .tohost,"aw",@progbits;                            \
        .align 6; .global tohost; tohost: .dword 0; .size tohost, 8;    \
        .align 6; .global fromhost; fromhost: .dword 0; .size fromhost, 8;\
        .popsection;                                                    \
        .align 4; .global begin_signature; begin_signature:

#define RVTEST_DATA_END .align 4; .global end_signature; end_signature:

#endif
