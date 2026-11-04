#pragma once

#include <cstdint>

namespace cvm::detail {

    /// RISC-V 扩展标签，每个标签唯一标识一种扩展
    namespace isa {
        struct rv32i {};
        struct rv64i {};
        /// 压缩指令；不引入寄存器状态，只决定取指宽度与指令表内容
        struct c {};
        struct m {};
        struct f {};
        struct d {};
        struct zicsr {};
    } // namespace isa

    /// 扩展的静态属性；未特化即不贡献位宽
    template <class E>
    struct isa_traits {
        static constexpr std::uint32_t xlen = 0;
    };
    template <>
    struct isa_traits<isa::rv32i> {
        static constexpr std::uint32_t xlen = 32;
    };
    template <>
    struct isa_traits<isa::rv64i> {
        static constexpr std::uint32_t xlen = 64;
    };
} // namespace cvm::detail
