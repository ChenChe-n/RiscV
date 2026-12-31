#pragma once

#include <optional>

/// 特权指令：MRET / SRET / WFI / SFENCE.VMA。
///
/// 编码都在 SYSTEM 操作码的 funct3=0 这一格里，与 ECALL / EBREAK 同一片空间：
/// 它们靠 funct7 与次一个源寄存器字段区分，因此 SRET 与 WFI 共用一个处理器，
/// 由 rs2 再分一次岔——同一条键上不可能挂两个处理器。
///
/// 这几条只在监督或用户模式启用时进表：没有特权级可分的时候，MRET 之类无从谈起，
/// 它们应当和未实现的编码一样报非法指令。

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/cpu/deliver.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2::detail::exec {

    namespace deliver {

        namespace detail {

            template <class Regs>
            inline constexpr bool in_machine(Regs& c) noexcept {
                return c.csr.level() == ::cvm2::mode_m;
            }

            /// MRET / SRET 之后要立刻把新的特权级下发给内存侧：返回指令落地的那一刻，
                /// 取指就已经按新的一级在查权限了
            template <class Regs, class Mem>
            trap_ptr resume(Regs& c, Mem& mem, std::uint64_t target) {
                c.pc = static_cast<decltype(c.pc)>(target);
                ::cvm2::detail::deliver::sync(c, mem);
                return nullptr;
            }

        } // namespace detail

        /// MRET：把特权级还回 MPP。只能在机器模式执行
        struct mret {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                if (d.rd != 0 || d.rs1 != 0 || d.rs2 != 2)
                    return make_trap(illegal_instruction{raw});
                if (!detail::in_machine(c))
                    return make_trap(illegal_instruction{raw});
                return detail::resume(c, mem, c.csr.leave_machine());
            }
        };

        /// SRET 与 WFI 共用 funct7=0x08：前者 rs2=2，后者 rs2=5
        struct system {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                if (d.rd != 0 || d.rs1 != 0)
                    return make_trap(illegal_instruction{raw});

                if (d.rs2 == 2) {
                    if constexpr (!::cvm2::detail::deliver::csr_t<Regs>::has_s)
                        return make_trap(illegal_instruction{raw});
                    else {
                        // 用户模式执行 SRET 是非法指令；监督模式在 TSR 置起时也不行
                        if (!detail::in_machine(c) &&
                            (c.csr.level() == ::cvm2::mode_u || c.csr.tsr()))
                            return make_trap(illegal_instruction{raw});
                        return detail::resume(c, mem, c.csr.leave_supervisor());
                    }
                }
                if (d.rs2 == 5) {
                    // WFI 让处理器停在这条指令上等中断。TW 置起时低特权级
                    // 不得用它，规范要求报非法指令。是否立刻结束等待由单步
                    // 入口采样中断后决定——指令层不碰 pc，也不推进计数
                    if (!detail::in_machine(c) && c.csr.tw())
                        return make_trap(illegal_instruction{raw});
                    c.csr.wait();
                    return nullptr;
                }
                return make_trap(illegal_instruction{raw});
            }
        };

        /// Shared SFENCE.VMA semantics for interpreter and JIT system helper.
        template <class Regs, class Mem>
        trap_ptr sfence_vma_semantics(Regs& c, Mem& mem, std::uint32_t raw,
                                      std::uint64_t rs1_value,
                                      std::uint64_t rs2_value) {
            if (enc::R::decode(raw).rd != 0)
                return make_trap(illegal_instruction{raw});
            if (c.csr.level() == ::cvm2::mode_u)
                return make_trap(illegal_instruction{raw});
            // Supervisor mode cannot execute SFENCE.VMA when TVM is set.
            if (!detail::in_machine(c) && c.csr.tvm())
                return make_trap(illegal_instruction{raw});
            const auto d = enc::R::decode(raw);
            if constexpr (requires { mem.note_sfence_vma(true, true); }) {
                // A legal no-op (such as a noncanonical Sv39 VA) still counts
                // as an executed instruction. Traps above never reach this note.
                mem.note_sfence_vma(d.rs1 == 0, d.rs2 == 0);
            }
            if constexpr (sizeof(xreg_t<Regs>) == 8 &&
                          requires { c.csr.satp_value(); }) {
                if (d.rs1 != 0 && ((c.csr.satp_value() >> 60) & 0xFu) == 8) {
                    const auto va = static_cast<std::uint64_t>(
                        static_cast<xreg_t<Regs>>(rs1_value));
                    if (static_cast<std::int64_t>(va << 25) >> 25 !=
                        static_cast<std::int64_t>(va)) {
                        c.pc += 4;
                        return nullptr;
                    }
                }
            }
            if constexpr (requires(Mem& m, typename Mem::jit_sfence_scope s) {
                              m.invalidate_translation(s);
                          }) {
                using scope_t = typename Mem::jit_sfence_scope;
                scope_t scope{};
                if (d.rs1 != 0)
                    scope.va = static_cast<std::uint64_t>(
                        static_cast<xreg_t<Regs>>(rs1_value));
                if (d.rs2 != 0) {
                    constexpr std::uint64_t asid_mask = sizeof(xreg_t<Regs>) == 8
                        ? 0xFFFFull : 0x1FFull;
                    scope.asid = static_cast<std::uint16_t>(rs2_value & asid_mask);
                    scope.include_global = false;
                }
                mem.invalidate_translation(scope);
            } else if constexpr (requires { mem.bump_version(); }) {
                mem.bump_version();
            }
            c.pc += 4;
            return nullptr;
        }

        struct sfence_vma {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const auto d = enc::R::decode(raw);
                const std::uint64_t rs1 = c.x.ld(d.rs1);
                const std::uint64_t rs2 = c.x.ld(d.rs2);
                return sfence_vma_semantics(c, mem, raw, rs1, rs2);
            }
        };

    } // namespace deliver

    inline constexpr auto privilege_set = merge(
        register_function<deliver::mret, inst_info{0x73, 0x0, 0x18}>(),
        register_function<deliver::system, inst_info{0x73, 0x0, 0x08}>());

    inline constexpr auto sfence_vma_set = merge(
        register_function<deliver::sfence_vma, inst_info{0x73, 0x0, 0x09}>());

    template <>
    struct sfence_vma_set_holder<true> {
        static constexpr auto value = sfence_vma_set;
    };

    template <>
    struct priv_set<32> {
        static constexpr auto value = privilege_set;
    };
    template <>
    struct priv_set<64> {
        static constexpr auto value = privilege_set;
    };

} // namespace cvm2::detail::exec
