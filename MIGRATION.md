# 结构迁移记录

本次迁移只动结构与命名，不动任何行为。每个步骤独立提交，提交前必须
`make test` 全绿；全部完成后另跑 `make test-clang` 与 `make rvtests`。
迁移前的状态用标签 `v0.1` 锚定，回退即回到该标签。

## 目标

1. **公开面归位**：用户每天要写的类型住 `cvm2::`，不再住 `detail`。
2. **一词一义**：消灭 `inst` 编码/执行两义、`priv` 三义、`tools` 混装。
3. **namespace 最多两层**：`cvm2::` 与 `cvm2::detail::<模块>`，消灭一切
   三级 `*_detail`。
4. **依赖图说真话**：删除死 include；部件模块之间的 include 只保留
   有真实依赖的一条（vram 的窗口策略由设备清单推导，这是设计使然）。
5. **文件名 = 主类型名**，碎片文件合并（65 个头 → 约 40 个）。

## 命名规范（迁入 conventions 的条款）

- 用户面只住 `cvm2::`；内部一律 `cvm2::detail::<模块>`；禁止三级命名空间。
- 一词一义：`decode` 编码、`exec` 执行、`deliver` 陷入交付、`csr` 控制
  状态、`counters` 计数器、`bits` 位操作、`bank` 寄存器堆。
- 头文件名 = 文件主类型名。
- include 只写真用到的符号所在头文件；能力判定统一 `has_*` 概念。

## 目标文件树

```
include/cvm2/
├─ cvm.hpp                用户唯一入口（收口后不再逐个包含指令模块）
├─ isa.hpp                cvm2::isa 扩展标签（提升出 detail；单文件分组不变）
├─ mode.hpp               cvm2::mode / mode_u·s·m（提升出 detail）
├─ trap.hpp               cvm2::trap 系（不变）
├─ time.hpp               cvm2::timebase_freq_hz 公开；换算收进 detail
├─ load/load.hpp          cvm2::load::load_vm（原 tools/elfload）
├─ vio/
│  ├─ vio.hpp             cvm2::vio 基础总线（不变）
│  ├─ bus.hpp             detail::bus 装配：device_list/machine_of/vio_of + 能力概念
│  └─ virtio_blk/uart/plic/mtime/msip.hpp   设备类（不变）
├─ vram/
│  ├─ vram.hpp            cvm2::vram 门面 + 内存侧策略推导（含唯一的 vram→vio 依赖）
│  ├─ storage.hpp pmp.hpp window.hpp reservation.hpp   （不变）
│  ├─ bare.hpp            裸模式（原 base.hpp）
│  ├─ paged.hpp           Sv32/Sv39 合并
│  ├─ ctx.hpp             mmu_ctx（原 mmu.hpp）
├─ cpu/
│  ├─ vcpu.hpp            cvm2::vcpu
│  ├─ deliver.hpp         detail::deliver 陷入交付（原 cpu/priv.hpp 的 privilege）
│  ├─ reg/
│  │  ├─ bank.hpp         拼装机制（原 core.hpp）
│  │  ├─ groups.hpp       聚合入口（原 reg.hpp）
│  │  ├─ base.hpp         通用寄存器（rv32i+rv64i 合并）
│  │  ├─ csr.hpp          csr_file（原 priv.hpp 的 priv_csr）
│  │  ├─ counters.hpp     计数器（原 zicntr.hpp）
│  │  └─ fp.hpp           浮点组（原 f.hpp）
│  ├─ exec/               指令执行（原 cpu/inst，5 基建并 3）
│  │  ├─ keys.hpp         inst_info / handler_fn / 位段 / 取指宽度判定
│  │  ├─ table.hpp        entry / merge / 建表（原 handler+registry+table）
│  │  ├─ exec.hpp         fetch / lookup / execute / make_inst_map（聚合模块 include）
│  │  └─ modules/…        十一个指令模块（内容不动）
│  └─ decode/decode.hpp   编码层（原 cvm2/inst/ 八文件并一，detail::decode）
└─ bits/bits.hpp          位操作原语（原 tools/ 五文件并一，detail::bits）
```

目录 `vio/`、`vram/`、`cpu/reg/` 保留原名：目录名与公开类型
（`cvm2::vio`、`cvm2::vram`）一致，改它只有 churn 没有收益——与本方案
最初草案的 `dev/`、`mem/` 不同，此处以实际执行为准。

## 步骤与验收

| # | 内容 | 验收 | 状态 |
| --- | --- | --- | --- |
| 0 | 打标签 v0.1、建立本文件 | tag 指向 eedc8c3 | ✅ |
| 1 | 删死 include（reg/priv、skeleton、inst/core 三处） | make test | ✅ |
| 2 | isa / mode 提升到 `cvm2::` | make test | ✅ |
| 3 | inst 正名：decode / exec，基建 5 并 3，模块聚合收进 exec | make test | ✅ |
| 4 | priv 正名：deliver / csr_file / counters / bank / base 合并 | make test | ✅ |
| 5 | tools 分家：bits + load | make test | ✅ |
| 6 | vio 拆 bus.hpp，time 收口，cvm.hpp 收口 | make test | ✅ |
| 7 | paged 合并 / 文档同步 / conventions 增命名条款 | 全套 + clang + rvtests | ✅ |

每步提交信息一行中文、`refactor:` 前缀。行为零变化：产物大小与
测试结果与 v0.1 一致（性能基准 `bench-prime` 抽查确认无退化）。

## 与原方案的偏差（执行时依实情调整）

- 目录 `vio/`、`vram/`、`cpu/reg/` 保留原名：目录名与公开类型一致，
  改名只有 churn 没有收益；`isa.hpp` 留在 `cpu/` 下。
- 「build.hpp 装配汇合」未采用：内存窗口策略与设备清单的依赖是设计
  使然（vram→vio/bus 一条边），强行加一层只会多一个间接点。
- Sv32 与 Sv39 未合并：两者的级数、页表项宽度与符号扩展差异真实存在，
  合并是伪去重；各自保留独立实现。
- `exec` 的基建拆成 keys / table / exec 三件而非两件，层次更干净：
  键与签名 → 注册与建表 → 取指与路由，模块只 include 最后一件。
- `exec` 内部的建表辅助直接上提到模块命名空间，未再保留 `detail`
  子命名空间；模块内部（如 zicsr）文件私有的分组视为文件局部实现，
  不在两层规则约束内。
