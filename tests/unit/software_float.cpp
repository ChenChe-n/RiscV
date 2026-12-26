// Software floating-point integration checks: bit-exact results, flags, and state isolation.

#include <cfenv>
#include <cstdint>
#include <cstdio>
#include <utility>

#include "../framework/framework.hpp"
#include "cvm/cvm.hpp"

namespace {
    namespace isa = cvm::isa;
    using cvmtest::check;

    using machine = cvm::vm<isa::rv64i, isa::f>;
    using machine_d = cvm::vm<isa::rv64i, isa::f, isa::d>;
    using privileged_machine =
        cvm::vm<isa::rv64i, isa::mode_u, isa::mode_s, isa::f, isa::d, isa::zicsr>;

    template <int From, int To>
    auto convert_with_flags(typename cvm::detail::exec::softfp::api<From>::raw x,
                            std::uint32_t rm = 0) {
        using namespace cvm::detail::exec::softfp;
        typename cvm::detail::exec::softfp::api<To>::raw result{};
        const auto flags = with_round(rm, [&] { result = convert<From, To>(x); });
        return std::pair{result, flags};
    }

    constexpr std::uint32_t r_inst(std::uint8_t rd, std::uint8_t rm, std::uint8_t rs1,
                                   std::uint8_t rs2, std::uint8_t funct7) {
        return cvm::detail::decode::R::encode(0x53, rd, rm, rs1, rs2, funct7);
    }
} // namespace

CVMT_CASE(softfloat_host_independence_and_state) {
    machine m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull); // 1.0f
    m.regs().f.st(11, 0xFFFF'FFFF'3380'0000ull); // half an ulp at 1.0f
    m.regs().f.fcsr = 0x02;                       // preserve an existing UF flag

    const auto old_mode = softfloat_roundingMode;
    const auto old_tininess = softfloat_detectTininess;
    const auto old_flags = softfloat_exceptionFlags;
    softfloat_roundingMode = softfloat_round_max;
    softfloat_detectTininess = softfloat_tininess_beforeRounding;
    softfloat_exceptionFlags = ::softfloat_flag_invalid;

    const int old_host_round = std::fegetround();
    const bool host_round_changed = old_host_round != -1 && std::fesetround(FE_DOWNWARD) == 0;
    const auto inst = r_inst(13, 0, 10, 11, 0x00); // FADD.S, RNE
    m.mem().store<std::uint32_t>(0, inst);
    const auto trap = m.step();

    check(!trap, "FADD.S should execute through SoftFloat");
    check(static_cast<std::uint32_t>(m.regs().f.ld(13)) == 0x3F80'0000u,
          "RNE result must not follow the host rounding mode");
    check((m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "SoftFloat NX must accumulate with the existing UF flag");
    check(softfloat_roundingMode == softfloat_round_max &&
              softfloat_detectTininess == softfloat_tininess_beforeRounding &&
              softfloat_exceptionFlags == ::softfloat_flag_invalid,
          "SoftFloat thread state must be restored after an instruction");
    if (host_round_changed) {
        check(std::fegetround() == FE_DOWNWARD, "FADD.S must not change the host rounding mode");
        std::fesetround(old_host_round);
    }
    softfloat_roundingMode = old_mode;
    softfloat_detectTininess = old_tininess;
    softfloat_exceptionFlags = old_flags;
}

CVMT_CASE(softfloat_fadd_s_d_rounding_and_flags_through_step) {
    machine s{0x4000};
    s.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull); // 1.0f
    s.regs().f.st(11, 0xFFFF'FFFF'3380'0000ull); // half an ulp at 1.0f
    s.regs().f.fcsr = 0x02;
    s.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 11, 0x00)); // FADD.S RNE
    check(!s.step(), "FADD.S RNE executes through machine.step()");
    check(static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x3F80'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x03u,
          "FADD.S RNE tie rounds to even and accumulates NX with existing UF");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x3FF0'0000'0000'0000ull); // 1.0
    d.regs().f.st(11, 0x3CA0'0000'0000'0000ull); // half an ulp at 1.0
    d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 11, 0x01)); // FADD.D RNE
    check(!d.step(), "FADD.D RNE executes through machine.step()");
    check(d.regs().f.ld(12) == 0x3FF0'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FADD.D RNE tie rounds to even and raises NX");
    d.regs().pc = 0;
    d.regs().f.fcsr = 0;
    d.mem().store<std::uint32_t>(0, r_inst(12, 3, 10, 11, 0x01)); // FADD.D RUP
    check(!d.step(), "FADD.D RUP executes through machine.step()");
    check(d.regs().f.ld(12) == 0x3FF0'0000'0000'0001ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FADD.D RUP rounds the halfway value upward and raises NX");
}

CVMT_CASE(softfloat_fadd_s_d_nan_and_signed_zero_through_step) {
    machine s{0x4000};
    s.regs().f.st(10, 0xFFFF'FFFF'7F80'0001ull); // signaling f32 NaN
    s.regs().f.st(11, 0xFFFF'FFFF'3F80'0000ull);
    s.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 11, 0x00));
    check(!s.step(), "FADD.S with signaling NaN executes");
    check(static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FADD.S canonicalizes signaling NaN and raises NV");
    s.regs().pc = 0;
    s.regs().f.st(10, 0xFFFF'FFFF'8000'0000ull);
    s.regs().f.st(11, 0xFFFF'FFFF'8000'0000ull);
    s.regs().f.fcsr = 0;
    check(!s.step(), "FADD.S of two negative zeros executes");
    check(static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x8000'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FADD.S preserves negative zero when both inputs are negative zero");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x7FF8'0000'0000'0042ull); // quiet f64 NaN
    d.regs().f.st(11, 0x3FF0'0000'0000'0000ull);
    d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 11, 0x01));
    check(!d.step(), "FADD.D with quiet NaN executes");
    check(d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FADD.D canonicalizes quiet NaN without raising NV");
    d.regs().pc = 0;
    d.regs().f.st(10, 0x8000'0000'0000'0000ull);
    d.regs().f.st(11, 0);
    d.regs().f.fcsr = 0;
    check(!d.step(), "FADD.D of opposite signed zeros executes");
    check(d.regs().f.ld(12) == 0 && (d.regs().f.fcsr & 0x1Fu) == 0,
          "FADD.D opposite signed zeros produce positive zero under RNE");
}

CVMT_CASE(softfloat_f_d_conversions_through_step) {
    machine_d m{0x4000};
    m.regs().f.st(10, 0x3FF0'0000'0000'0001ull); // just above 1.0
    m.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 1, 0x20)); // FCVT.S.D
    check(!m.step(), "FCVT.S.D executes through machine.step()");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F80'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D rounds to f32 and raises NX");
    m.regs().pc = 0;
    m.regs().f.fcsr = 0;
    m.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull);
    m.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 0, 0x21)); // FCVT.D.S
    check(!m.step(), "FCVT.D.S executes through machine.step()");
    check(m.regs().f.ld(12) == 0x3FF0'0000'0000'0000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.D.S exactly widens 1.0 without flags");
}

CVMT_CASE(softfloat_fs_off_fadd_traps_through_step) {
    privileged_machine m{0x4000};
    constexpr std::uint32_t fadd_d = r_inst(12, 0, 10, 11, 0x01);
    m.mem().store<std::uint32_t>(0, fadd_d);
    m.regs().csr.write(cvm::detail::reg::csr_addr::mtvec, 0x100);
    check(m.regs().csr.write(cvm::detail::reg::csr_addr::mstatus, 0),
          "FS can be cleared before executing FADD.D");
    check(!m.step(), "FS-Off FADD.D trap is delivered by machine.step()");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    m.regs().csr.read(cvm::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm::detail::reg::csr_addr::mepc, mepc);
    m.regs().csr.read(cvm::detail::reg::csr_addr::mtval, mtval);
    check(mcause == 2 && mepc == 0 && mtval == fadd_d && m.regs().pc == 0x100,
          "FS-Off FADD.D records illegal-instruction cause and exact trap PC/value");
}

CVMT_CASE(softfloat_reserved_rounding_modes_trap_through_step) {
    machine s{0x4000};
    s.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull);
    s.regs().f.st(11, 0xFFFF'FFFF'4000'0000ull);
    s.regs().f.st(12, 0xFFFF'FFFF'4120'0000ull); // Preserve destination on trap.
    s.mem().store<std::uint32_t>(0, r_inst(12, 5, 10, 11, 0x00)); // FADD.S rm=5.
    auto trap = s.step();
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap) && s.pc() == 0 &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'4120'0000ull && s.regs().f.fcsr == 0,
          "reserved static rounding mode traps before changing FP state");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x3FF0'0000'0000'0000ull);
    d.regs().f.st(11, 0x4000'0000'0000'0000ull);
    d.regs().f.st(12, 0x4008'0000'0000'0000ull);
    d.regs().f.fcsr = 6u << 5; // Reserved dynamic frm=6.
    d.mem().store<std::uint32_t>(0, r_inst(12, 7, 10, 11, 0x01)); // FADD.D, dyn.
    trap = d.step();
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap) && d.pc() == 0 &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull && d.regs().f.fcsr == (6u << 5),
          "reserved dynamic frm traps without changing destination or accrued flags");

    d.regs().f.fcsr = 0;
    d.mem().store<std::uint32_t>(0, r_inst(12, 5, 10, 1, 0x20)); // FCVT.S.D rm=5.
    trap = d.step();
    check(trap && std::holds_alternative<cvm::illegal_instruction>(*trap) && d.pc() == 0,
          "format conversion rejects reserved rounding mode");
}

CVMT_CASE(softfloat_f16_raw_conversions_and_rounding) {
    const auto [single_one, f16_to_f32_flags] = convert_with_flags<16, 32>(0x3C00);
    check(single_one == 0x3F80'0000u && f16_to_f32_flags == 0,
          "f16 1.0 converts exactly to f32 without flags");
    const auto [double_half_subnormal, f16_to_f64_flags] =
        convert_with_flags<16, 64>(0x0001);
    check(double_half_subnormal == 0x3E70'0000'0000'0000ull && f16_to_f64_flags == 0,
          "minimum f16 subnormal converts exactly to f64");
    const auto [half_one, f32_to_f16_flags] = convert_with_flags<32, 16>(0x3F80'0000u);
    check(half_one == 0x3C00 && f32_to_f16_flags == 0,
          "f32 1.0 converts exactly to f16 without flags");
    const auto [double_to_half_one, f64_to_f16_flags] =
        convert_with_flags<64, 16>(0x3FF0'0000'0000'0000ull);
    check(double_to_half_one == 0x3C00 && f64_to_f16_flags == 0,
          "f64 1.0 converts exactly to f16 without flags");

    // Exactly halfway between adjacent f16 values: RNE chooses the even lower value;
    // round-toward-maximum chooses the upper value. Both conversions are inexact.
    const auto [tie_rne, tie_rne_flags] = convert_with_flags<32, 16>(0x3F80'1000u, 0);
    const auto [tie_rup, tie_rup_flags] = convert_with_flags<32, 16>(0x3F80'1000u, 3);
    check(tie_rne == 0x3C00 && tie_rne_flags == ::softfloat_flag_inexact,
          "f32-to-f16 halfway conversion follows RNE and raises NX");
    check(tie_rup == 0x3C01 && tie_rup_flags == ::softfloat_flag_inexact,
          "f32-to-f16 conversion follows directed rounding and raises NX");

    const auto [min_subnormal, exact_subnormal_flags] =
        convert_with_flags<32, 16>(0x3380'0000u);
    check(min_subnormal == 0x0001 && exact_subnormal_flags == 0,
          "exact f16 subnormal conversion does not raise UF or NX");
    const auto [rounded_zero, tiny_flags] = convert_with_flags<32, 16>(0x3300'0000u);
    check(rounded_zero == 0 &&
              tiny_flags == (::softfloat_flag_underflow | ::softfloat_flag_inexact),
          "tiny inexact f32-to-f16 conversion raises UF and NX");

    const auto [quiet_nan, quiet_nan_flags] = convert_with_flags<32, 16>(0x7FC0'0000u);
    check((quiet_nan & 0x7C00u) == 0x7C00u && (quiet_nan & 0x03FFu) != 0 &&
              quiet_nan_flags == 0,
          "quiet NaN converts to a half NaN without NV");
    const auto [signaling_nan, signaling_nan_flags] =
        convert_with_flags<32, 16>(0x7F80'0001u);
    check((signaling_nan & 0x7C00u) == 0x7C00u && (signaling_nan & 0x03FFu) != 0 &&
              signaling_nan_flags == ::softfloat_flag_invalid,
          "signaling NaN conversion raises NV");
    const auto [half_nan, half_nan_flags] = convert_with_flags<16, 32>(0x7E55);
    check((half_nan & 0x7F80'0000u) == 0x7F80'0000u &&
              (half_nan & 0x007F'FFFFu) != 0 && half_nan_flags == 0,
          "quiet f16 NaN converts to f32 without flags");

}

CVMT_CASE(softfloat_underflow_and_invalid_conversion) {
    machine m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'0000'0001ull); // minimum positive f32 subnormal
    m.regs().f.st(11, 0xFFFF'FFFF'3F00'0000ull); // 0.5f
    const auto mul = r_inst(13, 0, 10, 11, 0x08); // FMUL.S
    const auto mul_trap = cvm::detail::exec::f::fp::binop<32, cvm::detail::exec::f::fp::arith::mul>::exec(
        m.regs(), m.mem(), m.io(), mul);
    check(!mul_trap, "FMUL.S should execute");
    check(static_cast<std::uint32_t>(m.regs().f.ld(13)) == 0,
          "half the minimum subnormal rounds to zero under RNE");
    check((m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "tiny inexact result must set UF and NX");

    m.regs().f.st(10, 0xFFFF'FFFF'7FC0'0000ull); // canonical qNaN
    const auto cvt = r_inst(5, 0, 10, 0, 0x60); // FCVT.W.S
    const auto cvt_trap = cvm::detail::exec::f::fp::to_int<32>::exec(m.regs(), m.mem(), m.io(), cvt);
    check(!cvt_trap, "FCVT.W.S should execute");
    check(static_cast<std::uint64_t>(m.regs().x.ld(5)) == 0x7FFF'FFFFu,
          "RISC-V NaN-to-signed-integer conversion saturates to INT_MAX");
    check((m.regs().f.fcsr & 0x1Fu) == 0x13u,
          "invalid conversion must set NV while preserving accumulated flags");
}

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
