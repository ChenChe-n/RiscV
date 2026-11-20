# 性能改进任务

本清单遵循一个硬门槛：性能数据在 WSL GCC 上取得；Windows、Clang、MSVC
与 MinGW 负责正确性和回归。每项改动都先做旧版/新版 A/B，测试单轮保持
100 ms 到 1 s；方差过大就增加轮数或延长测试时间。没有可信的稳定收益，
保留实现更简单且正确的一版，不提交另一版。

核心循环保持「一条客户机指令一次解释」。不做指令合并、超指令或 JIT。

## 顺序

- [x] T1 批量运行入口：已测并回退。WSL GCC 绑核 A/B 中无特权约慢 19%，特权约慢 30%；
  强制内联后仍为负提升。保留原 `step()` 单指令循环。
- [x] T2 热状态与冷状态分离：暂不实施。GCC `-S` 检查确认 `step()` 已内联，
  没有整体按值传递的寄存器组；当前状态分散在 CSR、内存上下文和设备上下文，
  直接拆分需要大范围改 handler 接口，缺少局部可验证的收益目标。
- [x] T3 中断可观察状态摘要：已实现并回退。PLIC generation A/B 两轮交替中，
  PLIC 档约慢 3%，全设备与无 PLIC 档也受状态布局影响出现负向结果；保留原路径。
- [ ] T4 浮点宿主状态路径：评估 Clang x86-64 的 MXCSR 方案，正确性优先于速度。
- [ ] T5 编译器 PGO：用 Linux 启动、Sv39 和设备混合负载训练，比较 GCC/Clang/MSVC。
- [ ] T6 复盘：只保留在至少两个独立工作负载上稳定改善的实现，更新性能文档。

每项完成后必须记录：构建版本、CPU 绑定方式、预热、轮数、单轮时长、A/B
原始数据、方差、正确性矩阵和是否提交。性能未达门槛时不得提交实现。

## DBG 观测扩展

- [x] D1 `dbg_steps`：单步生命周期统计；未启用时为空槽并通过默认 rv64gc A/B。
- [x] D2 `dbg_translate`：翻译缓存命中、未命中与页表遍历统计。已接入 Sv32/Sv39 的 TLB、页表遍历、PTE 读取和 Sv39 页内快路径计数；默认配置使用条件空槽与 `if constexpr`，不增加 debug 指针或计数分支。WSL GCC 与 MinGW 的 `debug`/`gating` 通过；Windows Clang 需在独立 Windows 构建目录复核。该项是可选 instrumentation，不宣称加速。
- [x] D3 `dbg_memory`：取指、数据访存和设备窗口统计。统计统一放在各内存模型的公共 `load/store/fetch` 入口，设备窗口访问随数据访存计数；启用扩展时记录次数与字节数，默认配置保留原有继承入口。WSL GCC、MinGW、Windows Clang 的 `debug`/`gating` 通过；WSL GCC 单轮 mixbench 的 Sv39 为 121.394 Mops，与 D2 基线 120.860 Mops 无可测退化。该项是可选 instrumentation，不宣称加速。
- [x] D4 `dbg_protection`：PMP 与权限复查统计。Linux 采样显示 2.16G 步仅 42.97M 次保护检查，且全部成功；检查只发生在翻译慢路径，当前不支持尝试 PMP 缓存优化。WSL GCC、MinGW、Windows Clang 的 `debug`/`gating` 通过。
- [x] D5 `dbg_interrupt`：中断采样、线变化、仲裁与交付统计。Linux 采样约 1.68G 步对应约 1.68G 次采样，但设备线仅变化 4 次、实际交付 87 次；减少采样频率可作为后续 A/B 候选，但必须验证定时器和设备时序。
- [x] D6 `dbg_trap`：取指/执行陷阱与交付统计。Linux 采样阶段仅记录 292 次陷阱，暂不是主要热点。WSL GCC、MinGW、Windows Clang 的 `debug`/`gating` 通过。
- [ ] D7 `dbg_virtio`：virtio 队列、请求和 DMA 统计。
- [ ] D8 `dbg_log`：可选宿主日志回调，冷路径优先，禁止污染默认热路径。
