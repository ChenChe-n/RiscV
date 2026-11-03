#pragma once

/// RISC-V RV32I 六种基础指令格式：R / I / S / B / U / J
/// 立即数落位由 imm_inst[] / imm_value[] 成对描述；B / J 的值段从 bit1 起，恒 0 的 bit0 不做映射。

#include "cvm/inst/b.hpp"
#include "cvm/inst/i.hpp"
#include "cvm/inst/j.hpp"
#include "cvm/inst/r.hpp"
#include "cvm/inst/s.hpp"
#include "cvm/inst/u.hpp"
