#pragma once

/// cvm 统一入口：包含标准模块与全部组件
/// 只用某个子集时直接包含对应目录下的头文件，避免带入不需要的扩展

#include "cvm/mode.hpp"
#include "cvm/trap.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/exec/modules/a.hpp"
#include "cvm/cpu/exec/modules/d.hpp"
#include "cvm/cpu/exec/modules/f.hpp"
#include "cvm/cpu/exec/modules/m.hpp"
#include "cvm/cpu/exec/modules/priv.hpp"
#include "cvm/cpu/exec/modules/rv32i.hpp"
#include "cvm/cpu/exec/modules/rv64i.hpp"
#include "cvm/cpu/exec/modules/zifencei.hpp"
#include "cvm/cpu/exec/modules/zicsr.hpp"
#include "cvm/cpu/deliver.hpp"

#include "cvm/vm/vm.hpp"
#include "cvm/tools/elfload.hpp" // vm 的自动化装载接口，宿主只需给路径
