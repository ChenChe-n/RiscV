# 设备树（Linux 适配器）

## 目标

把「启动 Linux」前最后一块结构性的活干掉：机器自己描述自己。
`cvm2::dt::generate(vm)` 从扩展清单与窗口布局导出扁平设备树（DTB），
固件按启动约定放进 a1，内核按自己的方式解析。设计原则的直接兑现：
**设备树是布局的序列化视图而不是输入**——清单里有什么，树里写什么；
裁掉一台设备，树里连节点都不出现。

## 现状

- 模块 `cvm2::dt`（`include/cvm2/machine/dtb.hpp`），返回
  `std::vector<std::byte>`，4 字节对齐，魔数大端 d0 0d fe ed。
- 节点随清单走：uart@10010000（ns16550a）、virtio@10000000
  （virtio,mmio）、plic@c000000、aclint-mswi / aclint-mtimer（CLINT
  三件套）。中断号取自设备自报的 irq_source，phandle 固定
  （PLIC=1、cpu 内部中断控制器=2）。
- `riscv,isa` 串从扩展标签如实生成——只写实现了的字母与扩展名，
  多写一个就是撒谎；`mmu-type` 随 sv39/sv32 标签出现。
- 有 MMU 时 ISA 串末尾必须带 `_svade`：本库在页表遍历里查 A/D 位，
  缺了就让客户机自己置位重试，规范把这件事定义为 svade 扩展。别只写
  `riscv,svade` 属性——内核不读它，只认 ISA 串（或 `riscv,isa-extensions`
  列表），漏了内核就按「硬件会更新 A/D」走，收到这个 fault 判成
  spurious，直接给进程 SIGSEGV。属性照写，但那是给人看的。
- `timebase-frequency` 用平台常量 `cvm2::timebase_freq_hz`；
  `memory` 节点从 `dram_base`（0x8000_0000）与内存上限算出；
  `chosen/stdout-path` 指向 serial0（earlycon 入口）。

SBI 侧的约定：宿主把 DTB 放在 0x8010_0000，固件校验大端魔数
（小端视图 0xEDFE0DD0）通过后放进 a1，否则 a1 = 0——负载与内核
都能按「没有树」退化。

## 验收

`tests/integration/guest/linux.cpp`：宿主侧用最小 FDT 遍历核对 token 平衡、
节点与属性齐全、串口 reg 等于设备自报基址、时间基准等于平台常量、
isa 串如实（缺 f/d 的配置就不该出现 f/d）；端到端把 DTB 放进
约定地址，负载按内核的方式解析出串口基址与时间基准，再在
**发现的地址**上做 earlycon 打出 'L'——地址来自树而不是写死。

## 注意事项

- 遍历器（宿主与负载各一份）都只认 BEGIN_NODE / END_NODE /
  PROP / NOP / END 五个 token；树坏了立即报错返回，不猜。
- 层深约定：根节点占第 1 层，cpus 在第 2 层。
- 内核真正跑起来时，ns16550a 还需要 `clock-frequency` 与
  `current-speed`（已写）；8250 驱动的分频计算若与瞬时 UART
  冲突，再按内核行为补 `reg-shift` 等属性。
- `tools/dtdump` 把本机生成的树写成一个 .dtb，交给 `dtc -I dtb -O dts`
  就能反编译出来看。怀疑「内核行为异常是树写错了」时，先把它和 qemu
  `-machine dumpdtb` 的树逐节点比对：改树只能改变内核的假设，改不了
  解释器的执行结果，两份树一样时问题就不在树上。注意反编译再编译的
  管线本身没问题，但把 isa 串改成宿主 CPU 并不具备的扩展会让 OpenSBI
  直接静默——比对可以，别拿它当实验手段。
