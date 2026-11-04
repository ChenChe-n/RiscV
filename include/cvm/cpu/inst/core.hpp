#pragma once

#include <cstdint>

#include "cvm/inst/core.hpp"
#include "cvm/tools/tools.hpp"
#include "cvm/trap.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm::cpu::inst {

    /// 通配：该字段不参与匹配
    inline constexpr std::uint8_t any = 0xFF;

    /// 一条指令的编码键
    /// 32 位：opcode = inst[6:2]，funct3 = inst[14:12]，funct7 = inst[31:25]
    /// 16 位：opcode 填 quadrant inst[1:0]，funct3 填 inst[15:13]，funct7 只能是 any
    /// funct7_mask 标出 funct7 里真正参与匹配的位：融合乘加的 rs3 占 funct7[6:2]，
    /// 只有 fmt[1:0] 属于指令本身，故掩码 0x03。
    struct inst_info {
        std::uint8_t opcode;
        std::uint8_t funct3;
        std::uint8_t funct7;
        std::uint8_t funct7_mask = 0x7F;
    };

    /// 默认掩码靠 NSDMI，常量求值时丢了会让整组编码退化成通配——在这里先钉死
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

    /// 取指；HasC 决定宽度与对齐要求。
    /// 未启用 C：一次整字读，pc 须 4 字节对齐；
    /// 启用 C：先读半个字判断长度，32 位再整字读，pc 须 2 字节对齐。
    /// 越界由 vram 抛 memory_fault
    template <bool HasC>
    inline std::uint32_t fetch(const vram& mem, std::uint64_t pc) {
        if constexpr (HasC) {
            if ((pc & 1u) != 0)
                throw misaligned_fetch(pc);
            // 半字一定对齐（上面刚查过）；整字可能与 4 的对齐差 2，规整走通用路径
            const std::uint16_t half = mem.load_aligned<std::uint16_t>(pc);
            return is_compressed(half) ? std::uint32_t{half} : mem.load<std::uint32_t>(pc);
        } else {
            if ((pc & 3u) != 0)
                throw misaligned_fetch(pc);
            return mem.load_aligned<std::uint32_t>(pc);
        }
    }

} // namespace cvm::cpu::inst
