#pragma once

/// 扁平分派：与 exec.hpp 同一套处理器与取指，区别只在「怎么找到处理器」。
/// 表版查三级表、经函数指针间接调用；这里用嵌套 switch 直接调用，
/// 每条指令由编译期 if 按扩展清单裁切，未命中的编码一律走同一个出口。
/// 这是 exec.hpp 的替换件，宿主只把 execute 的实参从表换成扩展清单：
///     detail::exec::execute<Ext...>(r, mem_, io_, f.inst);
///
/// 模块头自身包含 exec.hpp（处理器定义在那边），所以取指仍用它的 fetch。

#include <cstdint>
#include <type_traits>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/exec/exec.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2::detail::exec {

    /// 清单里有没有这个扩展；裁切全靠它，与表版的注册判定同义
    template <class E, class... Isa>
    inline constexpr bool has_isa = (std::is_same_v<E, Isa> || ...);

    /// 特权指令的门：有可切换的特权级才存在
    template <class... Isa>
    inline constexpr bool has_privilege =
        has_isa<::cvm2::isa::mode_s, Isa...> || has_isa<::cvm2::isa::mode_u, Isa...>;

    /// 未命中编码的唯一出口。每个 case 的失败路径都汇到这里，
    /// 编译器因此能把它们折成同一段代码——扁平版不比表版胖的前提。
    /// 指令自身的异常不走这里：处理器返回的现场要原样上送
    CVM_FORCE_INLINE trap_ptr illegal(std::uint32_t inst) {
        return make_trap(illegal_instruction{inst});
    }

    // ================================================================ 压缩编码

    /// 16 位编码：象限与 funct3 两维。RV32 与 RV64 只在四格上不同，
    /// 其余同名指令共用一个处理器
    template <class... Isa, class Regs, class Mem, class Io>
    trap_ptr compressed32(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        switch (quadrant_of(inst)) {
        case 0: {
            switch (compressed_funct3_of(inst)) {
            case 0: return rv32i_c::addi4spn::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fld::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2: return rv32i_c::lw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f_c::flw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 5:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fsd::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6: return rv32i_c::sw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f_c::fsw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 1: {
            switch (compressed_funct3_of(inst)) {
            case 0: return rv32i_c::addi::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv32i_c::jal::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv32i_c::li::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv32i_c::addi16sp_lui::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv32i_c::shift_logic::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5: return rv32i_c::j::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 6: return rv32i_c::beqz::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv32i_c::bnez::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 2: {
            switch (compressed_funct3_of(inst)) {
            case 0: return rv32i_c::slli::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fldsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2: return rv32i_c::lwsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f_c::flwsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 4: return rv32i_c::stack::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fsdsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6: return rv32i_c::swsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f_c::fswsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }
        }
        return illegal(inst);
    }

    /// RV64 与 RV32 的差别只有四格：C.LD / C.SD / C.LDSP / C.SDSP 占了
    /// RV32 上单精度压缩访存的位置，Q1 funct3=1 是 C.ADDIW 而不是 C.JAL
    template <class... Isa, class Regs, class Mem, class Io>
    trap_ptr compressed64(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        switch (quadrant_of(inst)) {
        case 0: {
            switch (compressed_funct3_of(inst)) {
            case 0: return rv64i_c::addi4spn::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fld::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2: return rv64i_c::lw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv64i_c::ld::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fsd::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6: return rv64i_c::sw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv64i_c::sd::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 1: {
            switch (compressed_funct3_of(inst)) {
            case 0: return rv64i_c::addi::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv64i_c::addiw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv64i_c::li::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv64i_c::addi16sp_lui::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv64i_c::shift_logic::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5: return rv64i_c::j::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 6: return rv64i_c::beqz::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv64i_c::bnez::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 2: {
            switch (compressed_funct3_of(inst)) {
            case 0: return rv64i_c::slli::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fldsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2: return rv64i_c::lwsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv64i_c::ldsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv64i_c::stack::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d_c::fsdsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6: return rv64i_c::swsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv64i_c::sdsp::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }
        }
        return illegal(inst);
    }

    // ============================================================ 32 位编码

    /// RV32 的主分派。case 标签是 inst[6:2]，注释里给完整操作码
    template <class... Isa, class Regs, class Mem, class Io>
    trap_ptr standard32(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        switch (opcode_of(inst)) {
        case 0: { // LOAD（0x03）
            switch (funct3_of(inst)) {
            case 0: return rv32i::lb::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv32i::lh::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv32i::lw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv32i::lbu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5: return rv32i::lhu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 1: { // LOAD-FP（0x07）
            switch (funct3_of(inst)) {
            case 2:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::flw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fld::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 3: { // MISC-MEM（0x0F）
            switch (funct3_of(inst)) {
            case 0: return rv32i::fence::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::zifencei, Isa...>)
                    return zifencei::fence_i::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 4: { // OP-IMM（0x13）
            switch (funct3_of(inst)) {
            case 0: return rv32i::addi::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                // 32 位的移位量只有 5 位，funct7 精确为零
                if (funct7_of(inst) == 0x00)
                    return rv32i::slli::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2: return rv32i::slti::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv32i::sltiu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv32i::xori::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5:
                if (funct7_of(inst) == 0x00)
                    return rv32i::srli::exec<Regs, Mem, Io>(regs, mem, io, inst);
                if (funct7_of(inst) == 0x20)
                    return rv32i::srai::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6: return rv32i::ori::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv32i::andi::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 5: // AUIPC（0x17）
            return rv32i::auipc::exec<Regs, Mem, Io>(regs, mem, io, inst);

        case 8: { // STORE（0x23）
            switch (funct3_of(inst)) {
            case 0: return rv32i::sb::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv32i::sh::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv32i::sw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 9: { // STORE-FP（0x27）
            switch (funct3_of(inst)) {
            case 2:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsd::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 11: { // AMO（0x2F）
            switch (funct3_of(inst)) {
            case 2:
                if constexpr (has_isa<::cvm2::isa::a, Isa...>)
                    return a::word::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 12: { // OP（0x33）
            switch (funct3_of(inst)) {
            case 0:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::add::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x20: return rv32i::sub::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mul::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 1:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::sll::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mulh::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 2:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::slt::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mulhsu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 3:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::sltu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mulhu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 4:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::xor_::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::div::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 5:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::srl::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x20: return rv32i::sra::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::divu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 6:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::or_::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::rem::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 7:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::and_::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::remu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 13: // LUI（0x37）
            return rv32i::lui::exec<Regs, Mem, Io>(regs, mem, io, inst);

        case 16: { // MADD（0x43）：只有格式位参与匹配
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmadd_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmadd_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 17: { // MSUB（0x47）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmsub_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmsub_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 18: { // NMSUB（0x4B）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fnmsub_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fnmsub_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 19: { // NMADD（0x4F）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fnmadd_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fnmadd_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 20: { // OP-FP（0x53）
            switch (funct7_of(inst)) {
            case 0x00:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fadd_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x01:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fadd_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x04:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsub_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x05:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsub_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x08:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmul_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x09:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmul_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x0C:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fdiv_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x0D:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fdiv_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x10:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsgnj_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x11:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsgnj_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x14:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmin_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x15:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmin_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x20:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_s_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x21:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_d_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x2C:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsqrt_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x2D:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsqrt_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x50:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fcmp_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x51:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcmp_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x60:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fcvt_to_int_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x61:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_to_int_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x68:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fcvt_from_int_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x69:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_from_int_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x70: // 类与搬运共用一格，靠 funct3 分
                switch (funct3_of(inst)) {
                case 0:
                    if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                        return f::fmv_x_w::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 1:
                    if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                        return f::fclass_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 0x71:
                switch (funct3_of(inst)) {
                case 0:
                    if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                        return d::fmv_x_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 1:
                    if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                        return d::fclass_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 0x78:
                if (funct3_of(inst) == 0) {
                    if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                        return f::fmv_w_x::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            case 0x79:
                if (funct3_of(inst) == 0) {
                    if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                        return d::fmv_d_x::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 24: { // BRANCH（0x63）
            switch (funct3_of(inst)) {
            case 0: return rv32i::beq::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv32i::bne::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv32i::blt::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5: return rv32i::bge::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 6: return rv32i::bltu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv32i::bgeu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 25: // JALR（0x67）
            if (funct3_of(inst) == 0)
                return rv32i::jalr::exec<Regs, Mem, Io>(regs, mem, io, inst);
            return illegal(inst);

        case 27: // JAL（0x6F）
            return rv32i::jal::exec<Regs, Mem, Io>(regs, mem, io, inst);

        case 28: { // SYSTEM（0x73）
            switch (funct3_of(inst)) {
            case 0:
                switch (funct7_of(inst)) {
                case 0x00: return rv32i::env::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x08:
                    if constexpr (has_privilege<Isa...>)
                        return deliver::system::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 0x09:
                    if constexpr (has_privilege<Isa...>)
                        return deliver::sfence_vma::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 0x18:
                    if constexpr (has_privilege<Isa...>)
                        return deliver::mret::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrs::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrc::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 5:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrwi::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrsi::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 7:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrci::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }
        }
        return illegal(inst);
    }

    // ============================================================ 64 位编码

    /// RV64 的主分派。比 RV32 多三条 LOAD/STORE 同族、字宽运算与 AMO.D
    template <class... Isa, class Regs, class Mem, class Io>
    trap_ptr standard64(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        switch (opcode_of(inst)) {
        case 0: { // LOAD（0x03）
            switch (funct3_of(inst)) {
            case 0: return rv64i::lb::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv64i::lh::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv64i::lw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv64i::ld::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv64i::lbu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5: return rv64i::lhu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 6: return rv64i::lwu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 1: { // LOAD-FP（0x07）
            switch (funct3_of(inst)) {
            case 2:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::flw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fld::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 3: { // MISC-MEM（0x0F）
            switch (funct3_of(inst)) {
            case 0: return rv64i::fence::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::zifencei, Isa...>)
                    return zifencei::fence_i::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 4: { // OP-IMM（0x13）
            switch (funct3_of(inst)) {
            case 0: return rv64i::addi::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                // 64 位的移位量占 funct7 的最低位，不参与匹配
                return rv64i::slli::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv64i::slti::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv64i::sltiu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv64i::xori::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5:
                // SRAI 只在两个具体值上登记，其余全部落到通配的 SRLI
                if (funct7_of(inst) == 0x20 || funct7_of(inst) == 0x21)
                    return rv64i::srai::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return rv64i::srli::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 6: return rv64i::ori::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv64i::andi::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 5: // AUIPC（0x17）
            return rv64i::auipc::exec<Regs, Mem, Io>(regs, mem, io, inst);

        case 6: { // OP-IMM-32（0x1B）
            switch (funct3_of(inst)) {
            case 0: return rv64i::addiw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1:
                if (funct7_of(inst) == 0x00)
                    return rv64i::slliw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 5:
                if (funct7_of(inst) == 0x00)
                    return rv64i::srliw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                if (funct7_of(inst) == 0x20)
                    return rv64i::sraiw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 8: { // STORE（0x23）
            switch (funct3_of(inst)) {
            case 0: return rv64i::sb::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv64i::sh::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 2: return rv64i::sw::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 3: return rv64i::sd::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 9: { // STORE-FP（0x27）
            switch (funct3_of(inst)) {
            case 2:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsd::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 11: { // AMO（0x2F）
            switch (funct3_of(inst)) {
            case 2:
                if constexpr (has_isa<::cvm2::isa::a, Isa...>)
                    return a::word::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::a, Isa...>)
                    return a::dword::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 12: { // OP（0x33）
            switch (funct3_of(inst)) {
            case 0:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::add::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x20: return rv64i::sub::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mul::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 1:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::sll::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mulh::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 2:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::slt::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mulhsu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 3:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::sltu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::mulhu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 4:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::xor_::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::div::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 5:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::srl::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x20: return rv64i::sra::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::divu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 6:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::or_::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::rem::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 7:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::and_::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return m::remu::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 13: // LUI（0x37）
            return rv64i::lui::exec<Regs, Mem, Io>(regs, mem, io, inst);

        case 14: { // OP-32（0x3B）
            switch (funct3_of(inst)) {
            case 0:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::addw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x20: return rv64i::subw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return rv64m::mulw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 1:
                if (funct7_of(inst) == 0x00)
                    return rv64i::sllw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 4:
                if (funct7_of(inst) == 0x01) {
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return rv64m::divw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            case 5:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::srlw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x20: return rv64i::sraw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x01:
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return rv64m::divuw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 6:
                if (funct7_of(inst) == 0x01) {
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return rv64m::remw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            case 7:
                if (funct7_of(inst) == 0x01) {
                    if constexpr (has_isa<::cvm2::isa::m, Isa...>)
                        return rv64m::remuw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 16: { // MADD（0x43）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmadd_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmadd_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 17: { // MSUB（0x47）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmsub_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmsub_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 18: { // NMSUB（0x4B）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fnmsub_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fnmsub_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 19: { // NMADD（0x4F）
            switch (funct7_of(inst) & 0x03u) {
            case 0:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fnmadd_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fnmadd_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 20: { // OP-FP（0x53）
            switch (funct7_of(inst)) {
            case 0x00:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fadd_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x01:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fadd_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x04:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsub_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x05:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsub_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x08:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmul_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x09:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmul_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x0C:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fdiv_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x0D:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fdiv_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x10:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsgnj_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x11:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsgnj_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x14:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fmin_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x15:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fmin_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x20:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_s_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x21:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_d_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x2C:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fsqrt_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x2D:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fsqrt_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x50:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fcmp_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x51:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcmp_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x60:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fcvt_to_int_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x61:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_to_int_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x68:
                if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                    return f::fcvt_from_int_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x69:
                if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                    return d::fcvt_from_int_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 0x70:
                switch (funct3_of(inst)) {
                case 0:
                    if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                        return f::fmv_x_w::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 1:
                    if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                        return f::fclass_s::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 0x71:
                switch (funct3_of(inst)) {
                case 0:
                    if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                        return d::fmv_x_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 1:
                    if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                        return d::fclass_d::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 0x78:
                if (funct3_of(inst) == 0) {
                    if constexpr (has_isa<::cvm2::isa::f, Isa...>)
                        return f::fmv_w_x::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            case 0x79:
                if (funct3_of(inst) == 0) {
                    if constexpr (has_isa<::cvm2::isa::d, Isa...>)
                        return d::fmv_d_x::exec<Regs, Mem, Io>(regs, mem, io, inst);
                }
                return illegal(inst);
            }
            return illegal(inst);
        }

        case 24: { // BRANCH（0x63）
            switch (funct3_of(inst)) {
            case 0: return rv64i::beq::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 1: return rv64i::bne::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 4: return rv64i::blt::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 5: return rv64i::bge::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 6: return rv64i::bltu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            case 7: return rv64i::bgeu::exec<Regs, Mem, Io>(regs, mem, io, inst);
            }
            return illegal(inst);
        }

        case 25: // JALR（0x67）
            if (funct3_of(inst) == 0)
                return rv64i::jalr::exec<Regs, Mem, Io>(regs, mem, io, inst);
            return illegal(inst);

        case 27: // JAL（0x6F）
            return rv64i::jal::exec<Regs, Mem, Io>(regs, mem, io, inst);

        case 28: { // SYSTEM（0x73）
            switch (funct3_of(inst)) {
            case 0:
                switch (funct7_of(inst)) {
                case 0x00: return rv64i::env::exec<Regs, Mem, Io>(regs, mem, io, inst);
                case 0x08:
                    if constexpr (has_privilege<Isa...>)
                        return deliver::system::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 0x09:
                    if constexpr (has_privilege<Isa...>)
                        return deliver::sfence_vma::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                case 0x18:
                    if constexpr (has_privilege<Isa...>)
                        return deliver::mret::exec<Regs, Mem, Io>(regs, mem, io, inst);
                    return illegal(inst);
                }
                return illegal(inst);
            case 1:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrw::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 2:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrs::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 3:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrc::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 5:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrwi::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 6:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrsi::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            case 7:
                if constexpr (has_isa<::cvm2::isa::zicsr, Isa...>)
                    return zicsr::csrrci::exec<Regs, Mem, Io>(regs, mem, io, inst);
                return illegal(inst);
            }
            return illegal(inst);
        }
        }
        return illegal(inst);
    }

    // ============================================================ 入口

    /// 扁平分派的入口。扩展清单给模板，寄存器组、内存与总线由实参推导，
    /// 位宽取自寄存器组——与表版 make_inst_map 的 Xlen 同源，不会错配
    template <class... Isa, class Regs, class Mem, class Io>
    trap_ptr execute(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        if (is_compressed(inst)) {
            if constexpr (has_isa<::cvm2::isa::c, Isa...>) {
                if constexpr (xlen_of<Regs> == 32)
                    return compressed32<Isa...>(regs, mem, io, inst);
                else
                    return compressed64<Isa...>(regs, mem, io, inst);
            } else {
                return illegal(inst);
            }
        }
        if constexpr (xlen_of<Regs> == 32)
            return standard32<Isa...>(regs, mem, io, inst);
        else
            return standard64<Isa...>(regs, mem, io, inst);
    }

} // namespace cvm2::detail::exec
