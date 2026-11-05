#pragma once

/// cvm 统一入口：包含标准模块与全部组件
/// 只用某个子集时直接包含对应目录下的头文件，避免带入不需要的扩展

#include "cvm/mode.hpp"
#include "cvm/trap.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/inst/modules/a.hpp"
#include "cvm/cpu/inst/modules/d.hpp"
#include "cvm/cpu/inst/modules/f.hpp"
#include "cvm/cpu/inst/modules/m.hpp"
#include "cvm/cpu/inst/modules/priv.hpp"
#include "cvm/cpu/inst/modules/rv32i.hpp"
#include "cvm/cpu/inst/modules/rv64i.hpp"
#include "cvm/cpu/inst/modules/zifencei.hpp"
#include "cvm/cpu/inst/modules/zicsr.hpp"
#include "cvm/cpu/priv.hpp"

#include "cvm/vm/vm.hpp"
#include "cvm/tools/elfload.hpp" // vm 的自动化装载接口，宿主只需给路径
