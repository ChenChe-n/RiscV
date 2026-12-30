# CVM v2 工程结构与依赖约定

状态：v2 工程结构迁移完成。GCC/Clang 全量构建与各 55 项 CTest 均通过；86 个公开头分别通过两编译器独立包含检查，项目头 include 图无环。三个 guest integration 因本机缺少交叉工具链按 77 跳过。

## 目标

v2 是破坏兼容的主版本。公开 include 根目录为 `cvm2/`，公开 namespace 为 `cvm2`，内部实现统一放在 `cvm2::detail` 下的一个模块 namespace。v1 的头文件路径、namespace 与构建入口在迁移结束后完全删除；不提供转发头或别名。

文件名描述主要类型或稳定职责。一个文件可以包含紧密相关的类型，但不能为了缩短文件而建立互相 include 的碎片。

## 目标目录

```text
include/cvm2/
  core/       bits, mode, port, time, trap, common value types
  isa/        extension tags, profiles, ISA composition metadata
  memory/     RAM, translation, protection, reservation and address spaces
  devices/    device interfaces, bus, IRQ lines, UART, timers, PLIC, virtio
  cpu/        architectural state, registers, decode, execution and dispatch
  machine/    VM assembly, machine configuration, DTB and image loading
  jit/        multi-backend JIT wrapping machine VM: control/, cache/, memory/,
              frontend/riscv/, arch/x86-64/, arch/riscv/, backend/ (zero OS headers)
  host/       host-facing network/NAT and explicitly requested OS integration
  cvm2.hpp    small public umbrella header

src/            non-template implementation, if introduced
examples/
  linux-console/ Linux boot console and platform-specific socket adapters
  ...            runnable examples, each with its own focused CMake target
tools/              repository maintenance and developer utilities only
tests/
  unit/<module>/  fast component and semantic tests
  integration/    composed machine and cross-module tests
  differential/   external simulator/toolchain comparisons
  guest/          guest sources and linker scripts
  support/        test framework and shared fixtures
  benchmark/      performance tests, outside default correctness labels
third_party/       pinned source dependencies only
out/               generated builds, downloads, compiler caches and test output
```

`out/` is the generated-data root for builds, test output and archived diagnostics. CMake Presets select named configurations under `out/build/<preset>`; dependency downloads, CMake caches and current guest outputs remain under that preset's build tree. Historical local diagnostics are grouped under `out/archive/`; active build scripts do not write to source-tree build directories.

## Dependency direction

Allowed compile-time dependencies point downward in this graph:

```text
core
  ↑
isa
  ↑
memory       devices
   \           /
       cpu
        ↑
      machine
        ↑   \
      host   jit (independent wrapper; does not change vm::step)
```

The arrows mean “may include or use”. More precisely:

- `core` depends only on the C++ standard library and platform declarations in `core/port.hpp`.
- `isa` may use `core`; it describes extension/profile choices and does not depend on CPU state.
- `memory` and `devices` may use `core` and the minimal ISA contracts they need. They do not include CPU register state or each other’s concrete implementations.
- `cpu` may use `core`, `isa`, and narrow memory/device interfaces. Execution handlers do not include the machine assembler.
- `machine` composes selected CPU, memory, and device components and owns integration policy such as DTB generation and image setup.
- `jit` is an independent JIT layer above `machine` (it wraps `cvm2::vm<Ext...>` and never modifies `vm::step`); host backends live in `jit/arch/<arch>/translate/` and are selected by template parameter. Its OS dual-mapping implementations live in the platform binding (`examples/linux-console/jit/jit_mem_*.cpp`, compiled into `cvm_jit_platform`). One narrow callback leaf `jit/memory/write_hook.hpp` (depending only on `<atomic>`, never including JIT/machine headers) is included by `memory` so guest RAM writes can invalidate overlapping JIT blocks; when no JIT instance is registered it is a single atomic load and branch. Detailed JIT layout is in `doc/jit-modules.md`.
- `host` adapts an assembled machine to explicit host facilities. Core and component layers never call host APIs.
- Tests and examples depend on the public library surface. Production headers never include test or example code.

When two components need a shared contract, move the contract to the lowest layer that owns its meaning. Do not solve a cycle with forward declarations that hide required definitions, a catch-all umbrella include, or a compatibility wrapper. The machine assembly layer is the only place that knows all concrete components at once.

## Public API and naming

- Public declarations use `namespace cvm2`; internal declarations use only `namespace cvm2::detail` or `namespace cvm2::detail::<module>`.
- Public headers include every standard and project header needed to parse that header on its own.
- Public headers do not rely on include order, precompiled-header state, or transitive imports from `cvm2.hpp`.
- Extension names retain their architectural spelling (`zba`, `zvbb`, `rva23u64`); C++ types, functions and values follow the project's consistent snake_case naming.
- A header basename names its main public type or stable role. ISA implementation modules are grouped by semantic family when that keeps dispatch and shared helpers cohesive; they are not split one handler per file.
- Include paths mirror the top-level module and stable responsibility, for example `cvm2/cpu/exec/modules/vector.hpp` and `cvm2/devices/uart.hpp`.

## Test and CMake naming

CTest names follow `<level>.<module>.<case>` (for example `unit.cpu.vector_compare`, `integration.guest.virtio`, and `benchmark.cpu.bench`). Labels are `unit`, `integration`, and `benchmark`; differential drivers stay available as manually run executables because their external toolchain work exceeds the default CTest time budget. Each test executable has a clear semantic boundary and links the same public target available to consumers.

Presets are the supported configure entry points. The root CMake project owns library targets and adds tests/examples through explicit options. A clean checkout must configure and build without relying on files from the old workspace. Developer convenience scripts may call presets, but must not define a second build graph.

## Migration sequence

1. Save the current pushed revision in `D:\oldcvm`; work on `v2/restructure` while keeping `main` unchanged.
2. Establish this contract and a reproducible baseline build/test record.
3. Move and rename core and ISA APIs; update all call sites and standalone-header checks.
4. Move memory and devices behind narrow component interfaces; remove include cycles.
5. Restructure CPU state, CSR, execution and vector families; preserve per-extension compile-time pruning.
6. Make machine assembly the single composition point, then move DTB and loader APIs there.
7. Move NAT and console integration to host/examples; keep `tools/` maintenance-only.
8. Reorganize tests and helpers, add presets and centralize all generated data under `out/`.
9. Run GCC and Clang full builds, tiered tests, public-header self-containment checks and performance comparisons against the saved baseline; remove all old entry points and commit each reviewable phase.

Each phase must compile before the next begins. Namespace and include path replacements are source changes, not aliases. The final migration commit must leave no old include path, namespace, Makefile build route, or source-tree build/cache convention.
