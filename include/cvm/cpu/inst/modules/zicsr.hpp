#pragma once

/// 控制状态寄存器的读写指令：三个寄存器版与三个立即数版。
/// 状态在寄存器组里；未启用该扩展时这六条编码不在表中。

#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/inst/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/f.hpp"
#include "cvm/cpu/reg/zicntr.hpp"
#include "cvm/trap.hpp"

namespace cvm::cpu::inst {

    namespace zicsr {

        /// CSR 地址是 inst[31:20] 的 12 位无符号数，不是 I 型立即数：
        /// 走 I::decode 会被符号扩展，0xF11 之类变成负数
        inline constexpr tools::bit_span csr_addr = {20, 32};

        namespace detail {

            /// 写回方式：整值替换 / 置位 / 清位
            enum class write_mode { swap, set, clear };

            /// 地址依次落机器模式 CSR、Zicntr 只读计数器、fcsr 三个切片；
            /// 后两者按寄存器组里有没有对应槽决定，未启用即不生成代码
            template <class Regs>
            bool csr_read(Regs& c, std::uint16_t addr, std::uint64_t& out) {
                if (c.csr.read(addr, out))
                    return true;
                if constexpr (::cvm::detail::reg::has_counters<Regs>::value) {
                    if (::cvm::detail::reg::counter_read(c.ctr, addr, out, xlen_of<Regs> == 32))
                        return true;
                }
                if constexpr (::cvm::detail::reg::has_freg<Regs>::value)
                    return ::cvm::detail::reg::fp_csr_read(c.f, addr, out);
                return false;
            }

            template <class Regs>
            bool csr_write(Regs& c, std::uint16_t addr, std::uint64_t v) {
                if (c.csr.write(addr, v))
                    return true;
                if constexpr (::cvm::detail::reg::has_freg<Regs>::value)
                    return ::cvm::detail::reg::fp_csr_write(c.f, addr, v);
                return false;
            }

            /// 六个 csrr* 的公共动作：校验地址 → 算新值 → 按需写回 → 旧值落 rd。
            /// 本 CSR 文件的读没有副作用，故 rd = x0 时也照读一次，地址校验只留一处。
            template <class Regs>
            trap_ptr csr_update(Regs& c, std::uint32_t raw, write_mode mode, std::uint64_t src) {
                const auto addr = static_cast<std::uint16_t>(field_of<csr_addr>(raw));
                const auto rd   = static_cast<std::uint8_t>(field_of<enc::bits::rd>(raw));

                std::uint64_t old = 0;
                if (!csr_read(c, addr, old))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t next = mode == write_mode::swap  ? src
                                           : mode == write_mode::set ? (old | src)
                                                                     : (old & ~src);

                // csrrs / csrrc 的源为 0 时规范要求整条指令不写
                if ((mode == write_mode::swap || src != 0) && !csr_write(c, addr, next))
                    return make_trap(illegal_instruction{raw});

                if (rd != 0)
                    c.x.st(rd, static_cast<xreg_t<Regs>>(old));
                c.pc += 4;
                return nullptr;
            }

        } // namespace detail

        /// 三个寄存器版与三个立即数版只差「源从哪来」和「怎么写回」，共用一份实现
        template <detail::write_mode Mode, bool Immediate>
        struct csr_access {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const auto rs1 = static_cast<std::uint8_t>(field_of<enc::bits::rs1>(raw));

                std::uint64_t src = 0;
                if constexpr (Immediate)
                    src = rs1; // inst[19:15] 的 5 位零扩展
                else
                    src = c.x.ld(rs1);

                return detail::csr_update<Regs>(c, raw, Mode, src);
            }
        };

        /// rd = CSR，CSR = rs1
        using csrrw = csr_access<detail::write_mode::swap, false>;
        /// rd = CSR，CSR |= rs1
        using csrrs = csr_access<detail::write_mode::set, false>;
        /// rd = CSR，CSR &= ~rs1
        using csrrc = csr_access<detail::write_mode::clear, false>;
        /// 同上三条，源取 inst[19:15]
        using csrrwi = csr_access<detail::write_mode::swap, true>;
        using csrrsi = csr_access<detail::write_mode::set, true>;
        using csrrci = csr_access<detail::write_mode::clear, true>;

    } // namespace zicsr

    /// 地址占满 inst[31:20]，funct7 必须通配；六条靠 funct3 区分
    inline constexpr auto zicsr_set = merge(
        register_function<zicsr::csrrw, inst_info{0x73, 0x1, any}>(),
        register_function<zicsr::csrrs, inst_info{0x73, 0x2, any}>(),
        register_function<zicsr::csrrc, inst_info{0x73, 0x3, any}>(),
        register_function<zicsr::csrrwi, inst_info{0x73, 0x5, any}>(),
        register_function<zicsr::csrrsi, inst_info{0x73, 0x6, any}>(),
        register_function<zicsr::csrrci, inst_info{0x73, 0x7, any}>());

    template <>
    struct inst_set_of<::cvm::detail::isa::zicsr> {
        static constexpr auto value = zicsr_set;
    };

} // namespace cvm::cpu::inst
