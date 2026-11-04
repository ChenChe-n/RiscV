#pragma once

#include <cstdint>

#include "cvm/inst/core.hpp"
#include "cvm/tools/tools.hpp"
#include "cvm/trap.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm::cpu::inst {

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
        using ::cvm::inst::bits::funct3;
        using ::cvm::inst::bits::funct7;

        inline constexpr tools::bit_span quadrant           = {0, 2};   // inst[1:0]
        inline constexpr tools::bit_span opcode             = {2, 7};   // inst[6:2]，低两位恒为 0b11
        inline constexpr tools::bit_span compressed_funct3  = {13, 16};  // inst[15:13]，压缩指令的 funct3
    } // namespace bits

    namespace detail {
        /// 从指令字按位段取出一个字段
        template <tools::bit_span Span>
        constexpr std::uint32_t field_of(std::uint32_t inst) noexcept {
            return tools::extract_bits<std::uint32_t, std::uint32_t, Span>(inst);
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
        return tools::extract_bits<std::uint8_t, std::uint32_t, bits::quadrant>(opcode) != 0x3u;
    }

    /// 指令字节长度
    constexpr std::uint32_t length(std::uint32_t inst) noexcept {
        return is_compressed(inst) ? 2u : 4u;
    }

    /// 取指结果：正常是一条编码，出错时带上原因
    struct fetch_result {
        std::uint32_t inst = 0;
        trap_ptr      err;

        explicit operator bool() const noexcept {
            return static_cast<bool>(err);
        }
    };

    /// 取指。是否启用压缩决定宽度与对齐要求：无压缩一次整字读、须四字节对齐；
    /// 有压缩先读半字判长度、须两字节对齐。
    /// 走的是内存的取指入口而不是数据入口：执行权限与取指一侧的有效特权级
    /// 都在那里判，混用数据入口等于让「可读」冒充「可执行」
    template <bool HasC, class Vram>
    inline fetch_result fetch(const Vram& mem, std::uint64_t pc) {
        if constexpr (HasC) {
            if ((pc & 1u) != 0) [[unlikely]]
                return {0, make_trap(misaligned_fetch{})};
            // 半字一定对齐（上面刚查过）；整字可能与 4 的对齐差 2，规整走通用路径
            load_result<std::uint16_t> half = mem.template fetch<std::uint16_t>(pc);
            if (half.err) [[unlikely]]
                return {0, std::move(half.err)};
            if (is_compressed(half.value))
                return {std::uint32_t{half.value}, {}};
            load_result<std::uint32_t> word = mem.template fetch<std::uint32_t>(pc);
            if (word.err) [[unlikely]]
                return {0, std::move(word.err)};
            return {word.value, {}};
        } else {
            if ((pc & 3u) != 0) [[unlikely]]
                return {0, make_trap(misaligned_fetch{})};
            load_result<std::uint32_t> word = mem.template fetch<std::uint32_t>(pc);
            if (word.err) [[unlikely]]
                return {0, std::move(word.err)};
            return {word.value, {}};
        }
    }

} // namespace cvm::cpu::inst
