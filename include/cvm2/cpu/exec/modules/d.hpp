#pragma once

/// 双精度浮点。寄存器与浮点控制状态全部沿用单精度那一套，
/// 实现模板也在那边，这里只换宽度并补上双精度自己的编码。
/// 两种格式之间的转换属于本扩展，只启用单精度时它们不在表里。

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/c.hpp"
#include "cvm2/cpu/exec/modules/f.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace d {

        using fld = f::fp::memory<64, false>;
        using fsd = f::fp::memory<64, true>;

        using fmadd_d  = f::fp::fused<64, 0>;
        using fmsub_d  = f::fp::fused<64, 1>;
        using fnmsub_d = f::fp::fused<64, 2>;
        using fnmadd_d = f::fp::fused<64, 3>;

        using fadd_d = f::fp::binop<64, f::fp::arith::add>;
        using fsub_d = f::fp::binop<64, f::fp::arith::sub>;
        using fmul_d = f::fp::binop<64, f::fp::arith::mul>;
        using fdiv_d = f::fp::binop<64, f::fp::arith::div>;

        using fsqrt_d  = f::fp::sqrt_op<64>;
        using fsgnj_d  = f::fp::sign_op<64>;
        using fmin_d   = f::fp::min_max<64>;
        using fcmp_d   = f::fp::compare<64>;
        using fclass_d = f::fp::classify<64>;

        using fcvt_to_int_d   = f::fp::to_int<64>;
        using fcvt_from_int_d = f::fp::from_int<64>;
        using fmv_x_d         = f::fp::move<64, true>;
        using fmv_d_x         = f::fp::move<64, false>;

        /// 双向格式转换：目标格式决定 funct7 的 fmt 位
        using fcvt_s_d = f::fp::convert<64, 32>;
        using fcvt_d_s = f::fp::convert<32, 64>;

    } // namespace d

    /// D：与 F 同构，只把 fmt 位放进 funct7 的低两位（S=00，D=01）
    inline constexpr auto d_set = with_fp_state_guard(merge(
        register_function<d::fld, inst_info{0x07, 0x3, any}>(),
        register_function<d::fsd, inst_info{0x27, 0x3, any}>(),

        register_function<d::fmadd_d, inst_info{0x43, any, 0x01, 0x03}>(),
        register_function<d::fmsub_d, inst_info{0x47, any, 0x01, 0x03}>(),
        register_function<d::fnmsub_d, inst_info{0x4B, any, 0x01, 0x03}>(),
        register_function<d::fnmadd_d, inst_info{0x4F, any, 0x01, 0x03}>(),

        register_function<d::fadd_d, inst_info{0x53, any, 0x01}>(),
        register_function<d::fsub_d, inst_info{0x53, any, 0x05}>(),
        register_function<d::fmul_d, inst_info{0x53, any, 0x09}>(),
        register_function<d::fdiv_d, inst_info{0x53, any, 0x0D}>(),
        register_function<d::fsqrt_d, inst_info{0x53, any, 0x2D}>(),
        register_function<d::fsgnj_d, inst_info{0x53, any, 0x11}>(),
        register_function<d::fmin_d, inst_info{0x53, 0x0, 0x15}>(),
        register_function<d::fmin_d, inst_info{0x53, 0x1, 0x15}>(),
        register_function<d::fcmp_d, inst_info{0x53, 0x0, 0x51}>(),
        register_function<d::fcmp_d, inst_info{0x53, 0x1, 0x51}>(),
        register_function<d::fcmp_d, inst_info{0x53, 0x2, 0x51}>(),
        register_function<d::fclass_d, inst_info{0x53, 0x1, 0x71}>(),
        register_function<d::fmv_x_d, inst_info{0x53, 0x0, 0x71}>(),
        register_function<d::fmv_d_x, inst_info{0x53, 0x0, 0x79}>(),
        register_function<d::fcvt_to_int_d, inst_info{0x53, any, 0x61}>(),
        register_function<d::fcvt_from_int_d, inst_info{0x53, any, 0x69}>(),
        register_function<d::fcvt_s_d, inst_info{0x53, any, 0x20}>(),
        register_function<d::fcvt_d_s, inst_info{0x53, any, 0x21}>()));

    template <>
    struct inst_set_of<::cvm2::isa::d> {
        static constexpr auto value = d_set;
    };

    // ------------------------------------------------------ D 的压缩访存

    namespace d_c {

        using fld   = f::fp::compressed_memory<64, false, true>;
        using fsd   = f::fp::compressed_memory<64, true, true>;
        using fldsp = f::fp::compressed_memory<64, false, false>;
        using fsdsp = f::fp::compressed_memory<64, true, false>;

    } // namespace d_c

    /// Q0 funct3=1/5 与 Q2 funct3=1/5 在 RV32、RV64 上都是双精度压缩访存
    inline constexpr auto d_c_set = with_fp_state_guard(merge(
        register_function<d_c::fld, inst_info{0x00, 0x1, any}>(),
        register_function<d_c::fsd, inst_info{0x00, 0x5, any}>(),
        register_function<d_c::fldsp, inst_info{0x02, 0x1, any}>(),
        register_function<d_c::fsdsp, inst_info{0x02, 0x5, any}>()));

    template <>
    struct compressed_d_set<32> {
        static constexpr auto value = d_c_set;
    };
    template <>
    struct compressed_d_set<64> {
        static constexpr auto value = d_c_set;
    };

} // namespace cvm2::detail::exec
