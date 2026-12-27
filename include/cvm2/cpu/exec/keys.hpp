#pragma once

/// 分派表的编码键与处理器约定：一条指令在表里的地址由
/// opcode / funct3 / funct7（或压缩的 quadrant / funct3）构成，
/// 处理器统一签名把寄存器组、内存与总线抽象成模板参数。

#include <cstdint>
#include <utility>

#include "cvm2/cpu/decode/decode.hpp"
#include "cvm2/core/trap.hpp"
#include "cvm2/core/bits.hpp"

namespace cvm2::detail::exec {

    /// 通配：该字段不参与匹配
    inline constexpr std::uint8_t any = 0xFF;

    /// 一条指令的编码键。32 位指令填操作码与两个功能码；
    /// 16 位压缩指令填象限与压缩功能码，第二位功能码只能是通配。
    /// 掩码标出高位功能码里真正属于指令本身的那几位——
    /// 融合乘加把第三个源寄存器放在这里，只有格式位参与匹配。
    struct inst_info {
        std::uint8_t opcode;
        std::uint8_t funct3;
        std::uint8_t funct7;
        std::uint8_t funct7_mask = 0x7F;
    };

    /// 默认掩码必须能在常量求值里存活，否则整组编码会退化成通配——在这里钉死
    static_assert(inst_info{0, 0, 0}.funct7_mask == 0x7F,
                  "inst_info: funct7_mask 的默认值在常量求值中被丢弃");

    /// 分派用位段；funct3 / funct7 复用编码层的定义
    namespace bits {
        using ::cvm2::detail::decode::bits::funct3;
        using ::cvm2::detail::decode::bits::funct7;

        inline constexpr cvm2::detail::bits::bit_span quadrant          = {0, 2};   // inst[1:0]
        inline constexpr cvm2::detail::bits::bit_span opcode            = {2, 7};   // inst[6:2]，低两位恒为 0b11
        inline constexpr cvm2::detail::bits::bit_span compressed_funct3 = {13, 16};  // inst[15:13]，压缩指令的 funct3
    } // namespace bits

    namespace detail {
        /// 从指令字按位段取出一个字段
        template <cvm2::detail::bits::bit_span Span>
        constexpr std::uint32_t field_of(std::uint32_t inst) noexcept {
            return cvm2::detail::bits::extract_bits<std::uint32_t, std::uint32_t, Span>(inst);
        }
    } // namespace detail

    /// inst[1:0]
    constexpr std::uint32_t quadrant_of(std::uint32_t inst) noexcept {
        return detail::field_of<bits::quadrant>(inst);
    }

    /// inst[6:2]，去掉恒为 0b11 的低两位
    constexpr std::uint32_t opcode_of(std::uint32_t inst) noexcept {
        return detail::field_of<bits::opcode>(inst);
    }

    /// inst[14:12]
    constexpr std::uint32_t funct3_of(std::uint32_t inst) noexcept {
        return detail::field_of<bits::funct3>(inst);
    }

    /// inst[15:13]，压缩指令的 funct3
    constexpr std::uint32_t compressed_funct3_of(std::uint32_t inst) noexcept {
        return detail::field_of<bits::compressed_funct3>(inst);
    }

    /// inst[31:25]
    constexpr std::uint32_t funct7_of(std::uint32_t inst) noexcept {
        return detail::field_of<bits::funct7>(inst);
    }

    /// 32 位指令的 quadrant 恒为 0b11，与压缩格式天然不重叠
    constexpr bool is_compressed(std::uint32_t inst) noexcept {
        return quadrant_of(inst) != 0x3u;
    }

    /// 注册键里的 opcode 落在压缩区间，即 quadrant 0-2
    constexpr bool is_compressed_opcode(std::uint8_t opcode) noexcept {
        return cvm2::detail::bits::extract_bits<std::uint8_t, std::uint32_t, bits::quadrant>(opcode) != 0x3u;
    }

    /// 指令字节长度
    constexpr std::uint32_t length(std::uint32_t inst) noexcept {
        return is_compressed(inst) ? 2u : 4u;
    }

    /// 处理器统一签名。第一个参数是寄存器组，后两个是内存与设备总线的抽象，
    /// 都是模板参数，指令层只依赖它们提供的访存能力。
    /// 返回空指针表示成功；出错时返回原因，寄存器组与 pc 保持本条指令执行前的状态
    template <class Regs, class Mem, class Io>
    using handler_fn = trap_ptr (*)(Regs&, Mem&, Io&, std::uint32_t);

    /// 处理器约定
    template <class Func, class Regs, class Mem, class Io>
    concept handler = requires(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        { Func::template exec<Regs, Mem, Io>(regs, mem, io, inst) } -> std::convertible_to<trap_ptr>;
    };

    /// 把处理器的模板版 exec 落成某个具体寄存器组与内存类型的函数指针
    template <class Regs, class Mem, class Io, class Func>
    constexpr trap_ptr thunk(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        return Func::template exec<Regs, Mem, Io>(regs, mem, io, inst);
    }

    /// 处理器操作的寄存器宽度，随寄存器组的 xlen 变化
    template <class Regs>
    using xreg_t = decltype(std::declval<Regs&>().x.ld(std::uint8_t{0}));

} // namespace cvm2::detail::exec
