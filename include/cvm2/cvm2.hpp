#pragma once

/// cvm 统一入口：一个 include 带齐全部公开能力。
/// 只用某个子集时直接包含对应目录下的头文件，避免带入不需要的扩展；
/// 指令模块的聚合在执行层（exec/exec.hpp），这里不再逐个罗列。

#include "cvm2/core/mode.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/core/trap.hpp"
#include "cvm2/core/time.hpp"

#include "cvm2/devices/bus.hpp"
#include "cvm2/memory/memory.hpp"

#include "cvm2/cpu/cpu.hpp"
#include "cvm2/cpu/deliver.hpp"

#include "cvm2/machine/machine.hpp"
#include "cvm2/machine/dtb.hpp"
#include "cvm2/machine/load.hpp" // vm 的自动化装载接口，宿主只需给路径
