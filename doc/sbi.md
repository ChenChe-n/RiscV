# SBI 固件与监督级负载

## 目标

为启动 Linux 准备的机器模式固件骨架，连同它的第一层验收：固件布好
机器并对外提供环境调用服务，负载在监督级用中断驱动的方式收发串口。
固件将来就是真正的第一级镜像——内核由它从块设备取入内存再跳入。

## 现状

固件与负载链成一个 ELF（`tests/guest/sbi/`），入口 `_start` 在
0x8000_0000，宿主经 `load_vm` 一次装载。

启动序列：mtimecmp 拉满 → PMP 两道 NAPOT（低 1 GiB 与
0x8000_0000 起的 1 GiB）→ 委派（同步异常给 S，S 自己的环境调用
除外；S 级三类中断给 S）→ menvcfg.STCE 与 mcounteren.CY|TM|IR
开门 → 装陷入向量与 MSIP 使能 → mret 进负载，a0 = hartid、
a1 = DTB（暂未生成，置零）、a2 = 0。

陷入帧在 `start.S`：mscratch 与主栈互换，全部整数寄存器入帧，
C 处理器按帧槽位取参数寄存器。监督级陷入直接压负载自己的栈。

服务面两代并存，按 a7 分流：

- **v2（EID ≥ 0x10）**：BASE 探测、TIME 的 set_timer（直接写
  stimecmp，Sstc 已开门）、CONSOLE 的 read/write、IPI 的 send_ipi
  （单 hart：敲 msip 设备）、SRST。返回 a0 = 错误码、a1 = 值。
- **v0.1 遗留**（a7 < 0x10）：set_timer、console_putchar/getchar、
  send_ipi。earlycon 与简单负载走这里。契约只许碰 a0——写 a1
  会冲掉调用者的活值，这是实测踩出来的坑。

IPI 链路：SBI 敲 msip 设备 → 机器级软件中断 → SBI 清源并把挂起位
挪到 mip.SSIP → 监督级收到 1 号中断。

负载（S 模式）验证的内容：经 SBI 的控制台收发、版本探测、IPI
链路、set_timer 到点（平台时基，2 ms）；串口收包全程中断驱动——
PLIC 的 S context 使能、IER.RX、WFI 等待，宿主在负载 WFI 时注入
字符，SEI 认领后回显。收到 'q' 置 gp = 1 停在 test_end。

## 注意事项

- 宿主测试的节奏：`run_until` 在等待态直接返回 `wait`；唤醒要
  `wake()` 加一次 `step()` 让 WFI 退休并把此刻的中断交付掉，
  之后 `run_until` 续跑。定时器走真实时钟，宿主按毫秒等。
- 栈顶贴着虚拟机内存上限（`vm{0x8001_0000}` 的 RAM 到
  0x8001_0000 为止），链接脚本里的 `_stack_top` 不能沿用
  大内存测试的旧约定，否则陷入帧的 store 全部访问失败。
- SVM 平台三件套的地址沿用 CLINT 布局：msip 0x0200_0000、
  mtimecmp 0x0200_4000、mtime 0x0200_BFF8；PLIC 0x0C00_0000、
  UART 0x1001_0000。设备树生成时这些地址从窗口布局表导出。

## 下一步（按依赖排）

1. 设备树生成器：从窗口布局表与频率常量拼出 DTB，SBI 把地址
   放进 a1；
2. 内核装载链路：盘上布局约定 + 固件里的极小 virtio 驱动；
3. 用真实 riscv64 内核镜像替换负载，earlycon 打出第一行字。
