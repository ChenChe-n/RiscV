#pragma once

/// cvm 统一入口：一个 include 带齐全部公开能力。
/// 只用某个子集时直接包含对应目录下的头文件，避免带入不需要的扩展；
/// 指令模块的聚合在执行层（exec/exec.hpp），这里不再逐个罗列。

#include "cvm/mode.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/trap.hpp"
#include "cvm/time.hpp"

#include "cvm/vio/bus.hpp"
#include "cvm/vram/vram.hpp"

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/deliver.hpp"

#include "cvm/vm/vm.hpp"
#include "cvm/dt/dtb.hpp"
#include "cvm/load/load.hpp" // vm 的自动化装载接口，宿主只需给路径
