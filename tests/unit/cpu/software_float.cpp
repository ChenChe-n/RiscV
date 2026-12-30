// Software floating-point integration checks: bit-exact results, flags, and state isolation.

#include <array>
#include <barrier>
#include <cfenv>
#include <cstdint>
#include <thread>
#include <cstdio>
#include <format>
#include <tuple>
#include <utility>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;

    using machine = cvm2::test_vm<isa::rv64i, isa::f>;
    using machine_d = cvm2::test_vm<isa::rv64i, isa::f, isa::d>;
    using machine_zfa_s = cvm2::test_vm<isa::rv64i, isa::f, isa::zfa>;
    using machine_zfa_d = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfa>;
    using machine_zfhmin = cvm2::test_vm<isa::rv64i, isa::f, isa::zfhmin>;
    using machine_zfhmin_d = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zfhmin>;
    using privileged_machine =
        cvm2::test_vm<isa::rv64i, isa::mode_u, isa::mode_s, isa::f, isa::d, isa::zicsr>;

    template <int From, int To>
    auto convert_with_flags(typename cvm2::detail::exec::softfp::api<From>::raw x,
                            std::uint32_t rm = 0) {
        using namespace cvm2::detail::exec::softfp;
        typename cvm2::detail::exec::softfp::api<To>::raw result{};
        const auto flags = with_round(rm, [&] { result = convert<From, To>(x); });
        return std::pair{result, flags};
    }

    constexpr std::uint32_t r_inst(std::uint8_t rd, std::uint8_t rm, std::uint8_t rs1,
                                   std::uint8_t rs2, std::uint8_t funct7) {
        return cvm2::detail::decode::R::encode(0x53, rd, rm, rs1, rs2, funct7);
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
    m.mem().template store<std::uint32_t>(0, inst);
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

CVMT_CASE(softfloat_rounding_and_flags_are_isolated_between_threads) {
    using namespace cvm2::detail::exec::softfp;
    std::barrier sync{2};
    std::array<std::uint32_t, 2> result{};
    std::array<std::uint32_t, 2> flags{};
    std::array<bool, 2> restored{};

    std::thread rne{[&] {
        softfloat_roundingMode = softfloat_round_max;
        softfloat_detectTininess = softfloat_tininess_beforeRounding;
        softfloat_exceptionFlags = softfloat_flag_invalid;
        flags[0] = with_round(0, [&] {
            sync.arrive_and_wait();
            result[0] = api<32>::add(0x3F800000u, 0x33800000u); // 1 + 2^-24
            sync.arrive_and_wait();
        });
        restored[0] = softfloat_roundingMode == softfloat_round_max &&
                      softfloat_detectTininess == softfloat_tininess_beforeRounding &&
                      softfloat_exceptionFlags == softfloat_flag_invalid;
    }};
    std::thread rup{[&] {
        softfloat_roundingMode = softfloat_round_min;
        softfloat_detectTininess = softfloat_tininess_afterRounding;
        softfloat_exceptionFlags = softfloat_flag_infinite;
        flags[1] = with_round(3, [&] {
            sync.arrive_and_wait();
            result[1] = api<32>::add(0x3F800000u, 0x33800000u); // 1 + 2^-24
            sync.arrive_and_wait();
        });
        restored[1] = softfloat_roundingMode == softfloat_round_min &&
                      softfloat_detectTininess == softfloat_tininess_afterRounding &&
                      softfloat_exceptionFlags == softfloat_flag_infinite;
    }};
    rne.join();
    rup.join();

    check(result[0] == 0x3F800000u && result[1] == 0x3F800001u,
          "concurrent RNE and RUP operations use independent SoftFloat rounding state");
    check(flags[0] == 1u && flags[1] == 1u && restored[0] && restored[1],
          "each thread accrues only its own flags and restores its SoftFloat TLS state");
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

    s.regs().pc = 0;
    s.regs().f.fcsr = (3u << 5) | 0x02u; // Dynamic RUP, preserve accrued UF.
    s.mem().store<std::uint32_t>(0, r_inst(12, 7, 10, 11, 0x00)); // FADD.S, rm=7 (dynamic).
    check(!s.step(), "FADD.S with dynamic rounding executes through machine.step()");
    check(static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x3F80'0001u &&
              s.regs().f.fcsr == ((3u << 5) | 0x03u),
          "FADD.S dynamic RUP uses frm and preserves accrued flags while adding NX");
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

CVMT_CASE(softfloat_f_d_instruction_families_through_step) {
    const auto fma = [](std::uint8_t opcode, std::uint8_t fmt, std::uint8_t rd,
                        std::uint8_t rm, std::uint8_t rs1, std::uint8_t rs2,
                        std::uint8_t rs3) {
        return (static_cast<std::uint32_t>(rs3) << 27) |
               (static_cast<std::uint32_t>(fmt) << 25) |
               (static_cast<std::uint32_t>(rs2) << 20) |
               (static_cast<std::uint32_t>(rs1) << 15) |
               (static_cast<std::uint32_t>(rm) << 12) |
               (static_cast<std::uint32_t>(rd) << 7) | opcode;
    };
    machine s{0x4000};
    s.regs().f.st(10, 0xFFFF'FFFF'4040'0000ull); // 3.0f
    s.regs().f.st(11, 0xFFFF'FFFF'3F80'0000ull); // 1.0f
    const auto run_s = [&](std::uint32_t inst) {
        s.regs().pc = 0;
        s.mem().store<std::uint32_t>(0, inst);
        return s.step();
    };
    check(!run_s(r_inst(12, 0, 10, 11, 0x04)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x4000'0000u,
          "FSUB.S subtracts through machine.step()");
    check(!run_s(r_inst(12, 0, 10, 11, 0x08)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x4040'0000u,
          "FMUL.S multiplies through SoftFloat");
    s.regs().f.st(10, 0xFFFF'FFFF'40C0'0000ull); // 6.0f
    s.regs().f.st(11, 0xFFFF'FFFF'4000'0000ull); // 2.0f
    check(!run_s(r_inst(12, 0, 10, 11, 0x0C)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x4040'0000u,
          "FDIV.S divides through SoftFloat");
    s.regs().f.st(10, 0xFFFF'FFFF'4080'0000ull); // 4.0f
    check(!run_s(r_inst(12, 0, 10, 0, 0x2C)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x4000'0000u,
          "FSQRT.S executes with rs2=0");
    s.regs().f.st(10, 0xFFFF'FFFF'4000'0000ull); // 2.0f
    s.regs().f.st(11, 0xFFFF'FFFF'4040'0000ull); // 3.0f
    s.regs().f.st(14, 0xFFFF'FFFF'3F80'0000ull); // 1.0f
    check(!run_s(fma(0x43, 0, 12, 0, 10, 11, 14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x40E0'0000u,
          "FMADD.S performs fused multiply-add");
    check(!run_s(fma(0x47, 0, 12, 0, 10, 11, 14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x40A0'0000u,
          "FMSUB.S computes a*b-c");
    check(!run_s(fma(0x4B, 0, 12, 0, 10, 11, 14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xC0A0'0000u,
          "FNMSUB.S computes -(a*b)+c");
    check(!run_s(fma(0x4F, 0, 12, 0, 10, 11, 14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xC0E0'0000u,
          "FNMADD.S computes -(a*b)-c");

    s.regs().f.st(10, 0xFFFF'FFFF'4000'0000ull); // +2
    s.regs().f.st(11, 0xFFFF'FFFF'C040'0000ull); // -3
    check(!run_s(r_inst(12, 0, 10, 11, 0x10)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xC000'0000u,
          "FSGNJ.S copies the second operand sign");
    check(!run_s(r_inst(12, 1, 10, 11, 0x10)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x4000'0000u,
          "FSGNJN.S negates the second operand sign");
    check(!run_s(r_inst(12, 2, 10, 11, 0x10)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xC000'0000u,
          "FSGNJX.S xors operand signs");
    check(!run_s(r_inst(12, 0, 10, 11, 0x14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xC040'0000u,
          "FMIN.S selects the numeric minimum");
    check(!run_s(r_inst(12, 1, 10, 11, 0x14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x4000'0000u,
          "FMAX.S selects the numeric maximum");
    s.regs().f.st(10, 0xFFFF'FFFF'4000'0000ull); // +2
    s.regs().f.st(11, 0xFFFF'FFFF'4040'0000ull); // +3
    check(!run_s(r_inst(5, 0, 10, 11, 0x50)) && s.regs().x.ld(5) == 1,
          "FLE.S writes integer true for an ordered less-or-equal comparison");
    check(!run_s(r_inst(5, 1, 10, 11, 0x50)) && s.regs().x.ld(5) == 1,
          "FLT.S writes integer true for a less-than comparison");
    check(!run_s(r_inst(5, 2, 10, 10, 0x50)) && s.regs().x.ld(5) == 1,
          "FEQ.S writes integer true for equal operands");
    s.regs().f.st(10, 0xFFFF'FFFF'FF80'0000ull); // -infinity
    check(!run_s(r_inst(5, 1, 10, 0, 0x70)) && s.regs().x.ld(5) == 1,
          "FCLASS.S classifies negative infinity");
    check(!run_s(r_inst(5, 0, 10, 0, 0x70)) && s.regs().x.ld(5) == 0xFFFF'FFFF'FF80'0000ull,
          "FMV.X.W sign extends the raw single-precision payload");
    s.regs().x.st(6, 0x3F80'0000u);
    check(!run_s(r_inst(12, 0, 6, 0, 0x78)) &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull,
          "FMV.W.X NaN-boxes the single-precision payload");

    s.regs().f.st(10, 0xFFFF'FFFF'4020'0000ull); // 2.5
    check(!run_s(r_inst(5, 0, 10, 0, 0x60)) && s.regs().x.ld(5) == 2,
          "FCVT.W.S uses RNE for positive halfway conversion");
    s.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFDull); // -3
    check(!run_s(r_inst(12, 0, 6, 0, 0x68)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xC040'0000u,
          "FCVT.S.W converts signed word to float");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x4008'0000'0000'0000ull); // 3.0
    d.regs().f.st(11, 0x3FF0'0000'0000'0000ull); // 1.0
    const auto run_d = [&](std::uint32_t inst) {
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, inst);
        return d.step();
    };
    check(!run_d(r_inst(12, 0, 10, 11, 0x05)) &&
              d.regs().f.ld(12) == 0x4000'0000'0000'0000ull,
          "FSUB.D subtracts through SoftFloat");
    check(!run_d(r_inst(12, 0, 10, 11, 0x09)) &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull,
          "FMUL.D multiplies through SoftFloat");
    d.regs().f.st(10, 0x4018'0000'0000'0000ull); // 6.0
    d.regs().f.st(11, 0x4000'0000'0000'0000ull); // 2.0
    check(!run_d(r_inst(12, 0, 10, 11, 0x0D)) &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull,
          "FDIV.D divides through SoftFloat");
    d.regs().f.st(10, 0x4010'0000'0000'0000ull); // 4.0
    check(!run_d(r_inst(12, 0, 10, 0, 0x2D)) &&
              d.regs().f.ld(12) == 0x4000'0000'0000'0000ull,
          "FSQRT.D executes with rs2=0");
    d.regs().f.st(10, 0x4000'0000'0000'0000ull); // 2.0
    d.regs().f.st(11, 0x4008'0000'0000'0000ull); // 3.0
    d.regs().f.st(14, 0x3FF0'0000'0000'0000ull); // 1.0
    check(!run_d(fma(0x43, 1, 12, 0, 10, 11, 14)) &&
              d.regs().f.ld(12) == 0x401C'0000'0000'0000ull,
          "FMADD.D performs fused multiply-add");
    check(!run_d(fma(0x47, 1, 12, 0, 10, 11, 14)) &&
              d.regs().f.ld(12) == 0x4014'0000'0000'0000ull,
          "FMSUB.D computes a*b-c");
    check(!run_d(fma(0x4B, 1, 12, 0, 10, 11, 14)) &&
              d.regs().f.ld(12) == 0xC014'0000'0000'0000ull,
          "FNMSUB.D computes -(a*b)+c");
    check(!run_d(fma(0x4F, 1, 12, 0, 10, 11, 14)) &&
              d.regs().f.ld(12) == 0xC01C'0000'0000'0000ull,
          "FNMADD.D computes -(a*b)-c");
    d.regs().f.st(10, 0xC000'0000'0000'0000ull); // -2
    d.regs().f.st(11, 0x4008'0000'0000'0000ull); // +3
    check(!run_d(r_inst(12, 0, 10, 11, 0x11)) &&
              d.regs().f.ld(12) == 0x4000'0000'0000'0000ull,
          "FSGNJ.D injects the source sign");
    check(!run_d(r_inst(12, 1, 10, 11, 0x11)) &&
              d.regs().f.ld(12) == 0xC000'0000'0000'0000ull,
          "FSGNJN.D negates the source sign");
    check(!run_d(r_inst(12, 2, 10, 11, 0x11)) &&
              d.regs().f.ld(12) == 0xC000'0000'0000'0000ull,
          "FSGNJX.D xors the source sign");
    check(!run_d(r_inst(12, 0, 10, 11, 0x15)) &&
              d.regs().f.ld(12) == 0xC000'0000'0000'0000ull,
          "FMIN.D selects the numeric minimum");
    check(!run_d(r_inst(12, 1, 10, 11, 0x15)) &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull,
          "FMAX.D selects the numeric maximum");
    check(!run_d(r_inst(5, 0, 10, 11, 0x51)) && d.regs().x.ld(5) == 1,
          "FLE.D compares ordered operands");
    check(!run_d(r_inst(5, 1, 10, 11, 0x51)) && d.regs().x.ld(5) == 1,
          "FLT.D compares ordered operands");
    check(!run_d(r_inst(5, 2, 10, 10, 0x51)) && d.regs().x.ld(5) == 1,
          "FEQ.D compares equal operands");
    d.regs().f.st(10, 0xFFF0'0000'0000'0000ull); // -infinity
    check(!run_d(r_inst(5, 1, 10, 0, 0x71)) && d.regs().x.ld(5) == 1,
          "FCLASS.D classifies negative infinity");
    check(!run_d(r_inst(5, 0, 10, 0, 0x71)) &&
              d.regs().x.ld(5) == 0xFFF0'0000'0000'0000ull,
          "FMV.X.D copies raw double-precision bits");
    d.regs().x.st(6, 0x3FF0'0000'0000'0000ull);
    check(!run_d(r_inst(12, 0, 6, 0, 0x79)) &&
              d.regs().f.ld(12) == 0x3FF0'0000'0000'0000ull,
          "FMV.D.X copies raw integer bits");

    d.regs().f.st(10, 0x4004'0000'0000'0000ull); // 2.5
    check(!run_d(r_inst(5, 0, 10, 0, 0x61)) && d.regs().x.ld(5) == 2,
          "FCVT.W.D uses RNE");
    d.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFDull); // -3
    check(!run_d(r_inst(12, 0, 6, 0, 0x69)) &&
              d.regs().f.ld(12) == 0xC008'0000'0000'0000ull,
          "FCVT.D.W converts signed word to double");

    s.regs().x.st(6, 0x100);
    s.mem().store<std::uint32_t>(0x100, 0x3F80'0000u);
    check(!run_s(cvm2::detail::decode::I::encode(0x07, 12, 2, 6, 0)) &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull,
          "FLW loads and NaN-boxes a single-precision value");
    check(!run_s(cvm2::detail::decode::S::encode(0x27, 2, 6, 12, 4)) &&
              s.mem().load<std::uint32_t>(0x104).value == 0x3F80'0000u,
          "FSW stores the low single-precision payload");
    d.regs().x.st(6, 0x108);
    d.mem().store<std::uint64_t>(0x108, 0x4008'0000'0000'0000ull);
    check(!run_d(cvm2::detail::decode::I::encode(0x07, 12, 3, 6, 0)) &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull,
          "FLD loads a double-precision value");
    check(!run_d(cvm2::detail::decode::S::encode(0x27, 3, 6, 12, 8)) &&
              d.mem().load<std::uint64_t>(0x110).value == 0x4008'0000'0000'0000ull,
          "FSD stores a double-precision value");
}

CVMT_CASE(softfloat_fsgnj_preserves_nan_payloads_without_flags) {
    machine s{0x4000};
    s.regs().f.st(11, 0xFFFF'FFFF'BF80'0000ull); // Negative sign source.
    const auto run_s = [&](std::uint32_t input) {
        s.regs().f.st(10, 0xFFFF'FFFF'0000'0000ull | input);
        s.regs().f.fcsr = 0x03;
        s.regs().pc = 0;
        s.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 11, 0x10)); // FSGNJ.S
        return s.step();
    };
    check(!run_s(0x7FC1'2345u), "FSGNJ.S executes with a quiet NaN payload");
    check(static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xFFC1'2345u &&
              s.regs().f.fcsr == 0x03,
          "FSGNJ.S injects sign without canonicalizing qNaN payload or changing flags");
    check(!run_s(0x7F81'2345u), "FSGNJ.S executes with a signaling NaN payload");
    check(static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0xFF81'2345u &&
              s.regs().f.fcsr == 0x03,
          "FSGNJ.S preserves sNaN payload and does not raise NV");

    machine_d d{0x4000};
    d.regs().f.st(11, 0xBFF0'0000'0000'0000ull); // Negative sign source.
    const auto run_d = [&](std::uint64_t input) {
        d.regs().f.st(10, input);
        d.regs().f.fcsr = 0x03;
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 11, 0x11)); // FSGNJ.D
        return d.step();
    };
    check(!run_d(0x7FF8'0000'0000'1234ull), "FSGNJ.D executes with a quiet NaN payload");
    check(d.regs().f.ld(12) == 0xFFF8'0000'0000'1234ull && d.regs().f.fcsr == 0x03,
          "FSGNJ.D injects sign without canonicalizing qNaN payload or changing flags");
    check(!run_d(0x7FF0'0000'0000'1234ull), "FSGNJ.D executes with a signaling NaN payload");
    check(d.regs().f.ld(12) == 0xFFF0'0000'0000'1234ull && d.regs().f.fcsr == 0x03,
          "FSGNJ.D preserves sNaN payload and does not raise NV");
}

CVMT_CASE(softfloat_fsgnj_reserved_funct3_traps_precisely) {
    machine s{0x4000};
    s.regs().f.st(12, 0xFFFF'FFFF'4120'0000ull);
    s.regs().f.fcsr = 0xDB;
    s.regs().pc = 0x100;
    s.mem().store<std::uint32_t>(0x100, r_inst(12, 3, 10, 11, 0x10));
    const auto trap_s = s.step();
    check(trap_s && std::holds_alternative<cvm2::illegal_instruction>(*trap_s),
          "FSGNJ.S rejects reserved funct3=3");
    check(s.regs().pc == 0x100 && s.regs().f.ld(12) == 0xFFFF'FFFF'4120'0000ull &&
              s.regs().f.fcsr == 0xDB,
          "reserved FSGNJ.S leaves PC, destination, and fcsr unchanged");

    machine_d d{0x4000};
    d.regs().f.st(12, 0x4012'3456'789A'BCDEull);
    d.regs().f.fcsr = 0xB7;
    d.regs().pc = 0x100;
    d.mem().store<std::uint32_t>(0x100, r_inst(12, 3, 10, 11, 0x11));
    const auto trap_d = d.step();
    check(trap_d && std::holds_alternative<cvm2::illegal_instruction>(*trap_d),
          "FSGNJ.D rejects reserved funct3=3");
    check(d.regs().pc == 0x100 && d.regs().f.ld(12) == 0x4012'3456'789A'BCDEull &&
              d.regs().f.fcsr == 0xB7,
          "reserved FSGNJ.D leaves PC, destination, and fcsr unchanged");
}

CVMT_CASE(softfloat_fma_single_rounding_distinguishes_separate_product_rounding) {
    machine m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'3F80'0001ull); // 1 + 2^-23
    m.regs().f.st(11, 0xFFFF'FFFF'3F7F'FFFEull); // 1 - 2^-23
    m.regs().f.st(14, 0xFFFF'FFFF'BF80'0000ull); // -1
    const auto fmadd_s = (14u << 27) | (11u << 20) | (10u << 15) |
                         (0u << 12) | (12u << 7) | 0x43u;
    m.regs().pc = 0;
    m.mem().store<std::uint32_t>(0, fmadd_s);
    check(!m.step(), "FMADD.S executes the fused cancellation boundary");
    check(static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0xA880'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FMADD.S rounds once to exact -2^-46 instead of separately rounding the product to one");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x3FF0'0000'0000'0001ull); // 1 + 2^-52
    d.regs().f.st(11, 0x3FEF'FFFF'FFFF'FFFEull); // 1 - 2^-52
    d.regs().f.st(14, 0xBFF0'0000'0000'0000ull); // -1
    const auto fmadd_d = (14u << 27) | (1u << 25) | (11u << 20) | (10u << 15) |
                         (12u << 7) | 0x43u;
    d.regs().pc = 0;
    d.mem().store<std::uint32_t>(0, fmadd_d);
    check(!d.step(), "FMADD.D executes the fused cancellation boundary");
    check(d.regs().f.ld(12) == 0xB970'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FMADD.D rounds once to exact -2^-104 instead of separately rounding the product to one");
}

CVMT_CASE(softfloat_flags_nan_rules_and_malformed_box_through_step) {
    machine s{0x4000};
    const auto run_s = [&](std::uint32_t inst) {
        s.regs().pc = 0;
        s.mem().store<std::uint32_t>(0, inst);
        return s.step();
    };
    s.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull); // 1.0
    s.regs().f.st(11, 0xFFFF'FFFF'3380'0000ull); // half an ulp
    check(!run_s(r_inst(12, 4, 10, 11, 0x00)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x3F80'0001u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FADD.S RMM rounds a halfway result away from zero and raises NX");
    s.regs().f.fcsr = 0;
    s.regs().f.st(11, 0xFFFF'FFFF'0000'0000ull); // +0.0
    check(!run_s(r_inst(12, 0, 10, 11, 0x0C)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7F80'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x08u,
          "FDIV.S finite nonzero divided by zero returns infinity and raises DZ");
    s.regs().f.st(10, 0xFFFF'FFFF'7F7F'FFFFull);
    s.regs().f.st(11, 0xFFFF'FFFF'7F7F'FFFFull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 10, 11, 0x00)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7F80'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x05u,
          "FADD.S overflow returns infinity and raises OF|NX");
    s.regs().f.st(10, 0xFFFF'FFFF'BF80'0000ull); // -1.0
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 10, 0, 0x2C)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FSQRT.S of a negative finite value returns canonical NaN and raises NV");
    s.regs().f.st(10, 0x0000'0000'3F80'0000ull); // malformed box is consumed as qNaN
    s.regs().f.st(11, 0xFFFF'FFFF'3F80'0000ull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 10, 11, 0x00)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "arithmetic consumes malformed NaN-box as canonical qNaN without NV");
    s.regs().f.st(10, 0xFFFF'FFFF'7FC0'1234ull); // qNaN
    s.regs().f.st(11, 0xFFFF'FFFF'3F80'0000ull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 2, 10, 11, 0x50)) && s.regs().x.ld(5) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FEQ.S with qNaN returns false without NV");
    check(!run_s(r_inst(5, 1, 10, 11, 0x50)) && s.regs().x.ld(5) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FLT.S with qNaN returns false and raises NV");
    s.regs().f.st(10, 0xFFFF'FFFF'7F80'0001ull); // sNaN
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 2, 10, 11, 0x50)) && s.regs().x.ld(5) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FEQ.S with sNaN returns false and raises NV");
    s.regs().f.st(10, 0xFFFF'FFFF'7FC0'1234ull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 10, 11, 0x14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x3F80'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FMIN.S with one qNaN returns the number without NV");
    s.regs().f.st(10, 0xFFFF'FFFF'7F80'0001ull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 10, 11, 0x14)) &&
              static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x3F80'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FMIN.S with one sNaN returns the number and raises NV");

    machine_d d{0x4000};
    const auto run_d = [&](std::uint32_t inst) {
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, inst);
        return d.step();
    };
    d.regs().f.st(10, 0x3FF0'0000'0000'0000ull);
    d.regs().f.st(11, 0);
    check(!run_d(r_inst(12, 0, 10, 11, 0x0D)) &&
              d.regs().f.ld(12) == 0x7FF0'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x08u,
          "FDIV.D finite nonzero divided by zero returns infinity and raises DZ");
    d.regs().f.st(10, 0x7FEF'FFFF'FFFF'FFFFull);
    d.regs().f.st(11, 0x7FEF'FFFF'FFFF'FFFFull);
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(12, 0, 10, 11, 0x01)) &&
              d.regs().f.ld(12) == 0x7FF0'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x05u,
          "FADD.D overflow returns infinity and raises OF|NX");
    d.regs().f.st(10, 0xBFF0'0000'0000'0000ull);
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(12, 0, 10, 0, 0x2D)) &&
              d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FSQRT.D of a negative finite value returns canonical NaN and raises NV");
    d.regs().f.st(10, 0x7FF8'0000'0000'1234ull);
    d.regs().f.st(11, 0x3FF0'0000'0000'0000ull);
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 2, 10, 11, 0x51)) && d.regs().x.ld(5) == 0 &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FEQ.D with qNaN returns false without NV");
    check(!run_d(r_inst(5, 0, 10, 11, 0x51)) && d.regs().x.ld(5) == 0 &&
              (d.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FLE.D with qNaN returns false and raises NV");
    d.regs().f.st(10, 0x7FF0'0000'0000'0001ull); // sNaN
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(12, 0, 10, 11, 0x15)) &&
              d.regs().f.ld(12) == 0x3FF0'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FMAX.D with one sNaN returns the number and raises NV");
}

CVMT_CASE(softfloat_fmin_fmax_signed_zero_and_two_nan_matrix) {
    machine s{0x4000};
    const auto run_s = [&](std::uint8_t funct3) {
        s.regs().pc = 0;
        s.mem().store<std::uint32_t>(0, r_inst(12, funct3, 10, 11, 0x14));
        return s.step();
    };

    s.regs().f.st(10, 0xFFFF'FFFF'8000'0000ull); // -0.0f
    s.regs().f.st(11, 0xFFFF'FFFF'0000'0000ull); // +0.0f
    check(!run_s(0) && static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x8000'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FMIN.S chooses negative zero when operands compare equal");
    check(!run_s(1) && static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FMAX.S chooses positive zero when operands compare equal");

    s.regs().f.st(10, 0xFFFF'FFFF'7FC0'1234ull); // qNaN
    s.regs().f.st(11, 0xFFFF'FFFF'7FC0'5678ull); // qNaN
    s.regs().f.fcsr = 0;
    check(!run_s(0) && static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FMIN.S with two qNaNs returns canonical NaN without NV");
    check(!run_s(1) && static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FMAX.S with two qNaNs returns canonical NaN without NV");

    s.regs().f.st(10, 0xFFFF'FFFF'7FC0'1234ull); // qNaN
    s.regs().f.st(11, 0xFFFF'FFFF'7F80'0001ull); // sNaN
    s.regs().f.fcsr = 0;
    check(!run_s(0) && static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FMIN.S with qNaN and sNaN returns canonical NaN and raises NV");
    s.regs().f.fcsr = 0;
    check(!run_s(1) && static_cast<std::uint32_t>(s.regs().f.ld(12)) == 0x7FC0'0000u &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FMAX.S with qNaN and sNaN returns canonical NaN and raises NV");

    machine_d d{0x4000};
    const auto run_d = [&](std::uint8_t funct3) {
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, r_inst(12, funct3, 10, 11, 0x15));
        return d.step();
    };

    d.regs().f.st(10, 0x8000'0000'0000'0000ull); // -0.0
    d.regs().f.st(11, 0);                        // +0.0
    check(!run_d(0) && d.regs().f.ld(12) == 0x8000'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FMIN.D chooses negative zero when operands compare equal");
    check(!run_d(1) && d.regs().f.ld(12) == 0 && (d.regs().f.fcsr & 0x1Fu) == 0,
          "FMAX.D chooses positive zero when operands compare equal");

    d.regs().f.st(10, 0x7FF8'0000'0000'1234ull); // qNaN
    d.regs().f.st(11, 0x7FF8'0000'0000'5678ull); // qNaN
    d.regs().f.fcsr = 0;
    check(!run_d(0) && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FMIN.D with two qNaNs returns canonical NaN without NV");
    check(!run_d(1) && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FMAX.D with two qNaNs returns canonical NaN without NV");

    d.regs().f.st(10, 0x7FF8'0000'0000'1234ull); // qNaN
    d.regs().f.st(11, 0x7FF0'0000'0000'0001ull); // sNaN
    d.regs().f.fcsr = 0;
    check(!run_d(0) && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FMIN.D with qNaN and sNaN returns canonical NaN and raises NV");
    d.regs().f.fcsr = 0;
    check(!run_d(1) && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FMAX.D with qNaN and sNaN returns canonical NaN and raises NV");
}

CVMT_CASE(softfloat_d_gating_and_reserved_scalar_encodings) {
    machine f_only{0x4000};
    f_only.regs().f.st(10, 0xFFFF'FFFF'3F80'0000ull);
    f_only.regs().f.st(12, 0xFFFF'FFFF'4120'0000ull);
    constexpr std::uint32_t fadd_d = r_inst(12, 0, 10, 11, 0x01);
    f_only.mem().store<std::uint32_t>(0, fadd_d);
    auto trap = f_only.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              f_only.regs().pc == 0 && f_only.regs().f.ld(12) == 0xFFFF'FFFF'4120'0000ull,
          "D-format arithmetic traps when the D extension is absent");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x3FF0'0000'0000'0000ull);
    d.regs().f.st(12, 0x4008'0000'0000'0000ull);
    d.regs().f.fcsr = 0x02;
    const auto run_d = [&](std::uint32_t inst) {
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, inst);
        return d.step();
    };
    trap = run_d(r_inst(12, 0, 10, 1, 0x2D)); // FSQRT.D requires rs2=0.
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) && d.regs().pc == 0 &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull && d.regs().f.fcsr == 0x02,
          "FSQRT.D rejects nonzero rs2 without changing destination or flags");
    trap = run_d(r_inst(12, 0, 10, 0, 0x20)); // FCVT.S.D requires rs2=1.
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) && d.regs().pc == 0 &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull && d.regs().f.fcsr == 0x02,
          "FCVT.S.D rejects a reserved source-format field before writeback");
}

CVMT_CASE(softfloat_fs_off_fadd_traps_through_step) {
    privileged_machine m{0x4000};
    constexpr std::uint32_t fadd_d = r_inst(12, 0, 10, 11, 0x01);
    m.mem().store<std::uint32_t>(0, fadd_d);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, 0x100);
    check(m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus, 0),
          "FS can be cleared before executing FADD.D");
    check(!m.step(), "FS-Off FADD.D trap is delivered by machine.step()");
    std::uint64_t mcause = 0, mepc = 0, mtval = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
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
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) && s.pc() == 0 &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'4120'0000ull && s.regs().f.fcsr == 0,
          "reserved static rounding mode traps before changing FP state");

    machine_d d{0x4000};
    d.regs().f.st(10, 0x3FF0'0000'0000'0000ull);
    d.regs().f.st(11, 0x4000'0000'0000'0000ull);
    d.regs().f.st(12, 0x4008'0000'0000'0000ull);
    d.regs().f.fcsr = 6u << 5; // Reserved dynamic frm=6.
    d.mem().store<std::uint32_t>(0, r_inst(12, 7, 10, 11, 0x01)); // FADD.D, dyn.
    trap = d.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) && d.pc() == 0 &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull && d.regs().f.fcsr == (6u << 5),
          "reserved dynamic frm traps without changing destination or accrued flags");

    d.regs().f.fcsr = 0;
    d.mem().store<std::uint32_t>(0, r_inst(12, 5, 10, 1, 0x20)); // FCVT.S.D rm=5.
    trap = d.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) && d.pc() == 0,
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

CVMT_CASE(softfloat_zfhmin_nan_boxing_nan_flags_and_reserved_rs2) {
    machine_zfhmin h{0x4000};
    const auto run_h = [&](std::uint32_t inst) {
        h.regs().pc = 0;
        h.mem().store<std::uint32_t>(0, inst);
        return h.step();
    };

    h.regs().f.st(10, 0xFFFF'FFFF'FFFF'7E55ull); // boxed H qNaN with payload
    h.regs().f.fcsr = 0x08;
    check(!run_h(r_inst(12, 0, 10, 2, 0x20)) &&
              h.regs().f.ld(12) == 0xFFFF'FFFF'7FC0'0000ull && h.regs().f.fcsr == 0x08,
          "FCVT.S.H canonicalizes boxed qNaN without NV and preserves accrued DZ");
    h.regs().f.st(10, 0xFFFF'FFFF'FFFF'7C01ull); // boxed H sNaN
    h.regs().f.fcsr = 0x08;
    check(!run_h(r_inst(12, 0, 10, 2, 0x20)) &&
              h.regs().f.ld(12) == 0xFFFF'FFFF'7FC0'0000ull && h.regs().f.fcsr == 0x18,
          "FCVT.S.H canonicalizes boxed sNaN and accrues NV");
    h.regs().f.st(10, 0x0000'0000'0000'7E55ull); // malformed H NaN-box reads as canonical qNaN
    h.regs().f.fcsr = 0x08;
    check(!run_h(r_inst(12, 0, 10, 2, 0x20)) &&
              h.regs().f.ld(12) == 0xFFFF'FFFF'7FC0'0000ull && h.regs().f.fcsr == 0x08,
          "FCVT.S.H consumes malformed H boxing as qNaN without NV");

    h.regs().f.st(10, 0xFFFF'FFFF'7FC1'2345ull); // boxed S qNaN with payload
    h.regs().f.fcsr = 0x08;
    check(!run_h(r_inst(12, 0, 10, 0, 0x22)) &&
              h.regs().f.ld(12) == 0xFFFF'FFFF'FFFF'7E00ull && h.regs().f.fcsr == 0x08,
          "FCVT.H.S canonicalizes qNaN, NaN-boxes the result, and preserves accrued DZ");
    h.regs().f.st(10, 0xFFFF'FFFF'7F81'2345ull); // boxed S sNaN with payload
    h.regs().f.fcsr = 0x08;
    check(!run_h(r_inst(12, 0, 10, 0, 0x22)) &&
              h.regs().f.ld(12) == 0xFFFF'FFFF'FFFF'7E00ull && h.regs().f.fcsr == 0x18,
          "FCVT.H.S canonicalizes sNaN, NaN-boxes the result, and accrues NV");

    const auto check_h_illegal = [&](std::uint32_t inst, const char* label) {
        h.regs().f.st(12, 0xFFFF'FFFF'3F80'0000ull);
        h.regs().f.fcsr = 0x0B;
        const auto trap = run_h(inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  h.regs().pc == 0 && h.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull &&
                  h.regs().f.fcsr == 0x0B,
              label);
    };
    check_h_illegal(r_inst(12, 0, 10, 0, 0x20),
                    "FCVT.S.H rejects reserved rs2 without changing destination, flags, or PC");
    check_h_illegal(r_inst(12, 0, 10, 1, 0x22),
                    "FCVT.H.S rejects reserved rs2 without changing destination, flags, or PC");

    machine_zfhmin_d d{0x4000};
    d.regs().f.st(10, 0xFFFF'FFFF'FFFF'7E55ull); // boxed H qNaN with payload
    d.regs().f.fcsr = 0x08;
    d.regs().pc = 0;
    d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 2, 0x21)); // FCVT.D.H
    check(!d.step() && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              d.regs().f.fcsr == 0x08,
          "FCVT.D.H canonicalizes qNaN without NV and preserves accrued DZ");
    d.regs().f.st(10, 0xFFFF'FFFF'FFFF'7C01ull); // boxed H sNaN
    d.regs().f.fcsr = 0x08;
    d.regs().pc = 0;
    d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 2, 0x21));
    check(!d.step() && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              d.regs().f.fcsr == 0x18,
          "FCVT.D.H canonicalizes sNaN and accrues NV");
    d.regs().f.st(10, 0x0000'0000'0000'7C01ull); // malformed H NaN-box
    d.regs().f.fcsr = 0x08;
    d.regs().pc = 0;
    d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 2, 0x21));
    check(!d.step() && d.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              d.regs().f.fcsr == 0x08,
          "FCVT.D.H consumes malformed H boxing as qNaN without NV");

    const auto check_d_illegal = [&](std::uint32_t inst, const char* label) {
        d.regs().pc = 0;
        d.regs().f.st(12, 0x0123'4567'89AB'CDEFull);
        d.regs().f.fcsr = 0x0B;
        d.mem().store<std::uint32_t>(0, inst);
        const auto trap = d.step();
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  d.regs().pc == 0 && d.regs().f.ld(12) == 0x0123'4567'89AB'CDEFull &&
                  d.regs().f.fcsr == 0x0B,
              label);
    };
    check_d_illegal(r_inst(12, 0, 10, 1, 0x21),
                    "FCVT.D.H rejects reserved rs2 without changing destination, flags, or PC");
    check_d_illegal(r_inst(12, 0, 10, 2, 0x22),
                    "FCVT.H.D rejects reserved rs2 without changing destination, flags, or PC");

    machine_zfhmin no_d{0x4000};
    no_d.regs().f.st(12, 0xFFFF'FFFF'3F80'0000ull);
    no_d.regs().f.fcsr = 0x0B;
    no_d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 2, 0x21)); // FCVT.D.H
    const auto no_d_trap = no_d.step();
    check(no_d_trap && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap) &&
              no_d.regs().pc == 0 && no_d.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull &&
              no_d.regs().f.fcsr == 0x0B,
          "FCVT.D.H without D traps and preserves destination, flags, and PC");
    no_d.regs().pc = 0;
    no_d.mem().store<std::uint32_t>(0, r_inst(12, 0, 10, 1, 0x22)); // FCVT.H.D
    const auto no_d_trap_reverse = no_d.step();
    check(no_d_trap_reverse && std::holds_alternative<cvm2::illegal_instruction>(*no_d_trap_reverse) &&
              no_d.regs().pc == 0 && no_d.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull &&
              no_d.regs().f.fcsr == 0x0B,
          "FCVT.H.D without D traps and preserves destination, flags, and PC");
}

CVMT_CASE(softfloat_underflow_and_invalid_conversion) {
    machine m{0x4000};
    m.regs().f.st(10, 0xFFFF'FFFF'0000'0001ull); // minimum positive f32 subnormal
    m.regs().f.st(11, 0xFFFF'FFFF'3F00'0000ull); // 0.5f
    const auto mul = r_inst(13, 0, 10, 11, 0x08); // FMUL.S
    const auto mul_trap = cvm2::detail::exec::f::fp::binop<32, cvm2::detail::exec::f::fp::arith::mul>::exec(
        m.regs(), m.mem(), m.io(), mul);
    check(!mul_trap, "FMUL.S should execute");
    check(static_cast<std::uint32_t>(m.regs().f.ld(13)) == 0,
          "half the minimum subnormal rounds to zero under RNE");
    check((m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "tiny inexact result must set UF and NX");

    m.regs().f.st(10, 0xFFFF'FFFF'7FC0'0000ull); // canonical qNaN
    const auto cvt = r_inst(5, 0, 10, 0, 0x60); // FCVT.W.S
    const auto cvt_trap = cvm2::detail::exec::f::fp::to_int<32>::exec(m.regs(), m.mem(), m.io(), cvt);
    check(!cvt_trap, "FCVT.W.S should execute");
    check(static_cast<std::uint64_t>(m.regs().x.ld(5)) == 0x7FFF'FFFFu,
          "RISC-V NaN-to-signed-integer conversion saturates to INT_MAX");
    check((m.regs().f.fcsr & 0x1Fu) == 0x13u,
          "invalid conversion must set NV while preserving accumulated flags");
}


CVMT_CASE(softfloat_integer_conversion_forms_boundaries_and_flags_through_step) {
    machine s{0x4000};
    const auto run_s = [&](std::uint32_t inst) {
        s.regs().pc = 0;
        s.mem().store<std::uint32_t>(0, inst);
        return s.step();
    };
    machine_d d{0x4000};
    const auto run_d = [&](std::uint32_t inst) {
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, inst);
        return d.step();
    };

    // FCVT.{W,WU,L,LU}.S/D: rs2 selects the integer type; funct3 is rm.
    s.regs().f.st(10, 0xFFFF'FFFF'4F00'0000ull); // 2^31
    check(!run_s(r_inst(5, 0, 10, 1, 0x60)) && s.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.WU.S sign-extends the exact 32-bit unsigned result on RV64");
    s.regs().f.st(10, 0xFFFF'FFFF'CF00'0000ull); // -2^31
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 2, 0x60)) && s.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.L.S converts the signed 32-bit boundary exactly");
    s.regs().f.st(10, 0xFFFF'FFFF'4F80'0000ull); // 2^32
    check(!run_s(r_inst(5, 0, 10, 3, 0x60)) && s.regs().x.ld(5) == 0x1'0000'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.LU.S converts 2^32 exactly");

    d.regs().f.st(10, 0x41EF'FFFF'FFE0'0000ull); // 2^32 - 1
    check(!run_d(r_inst(5, 0, 10, 1, 0x61)) && d.regs().x.ld(5) == 0xFFFF'FFFF'FFFF'FFFFull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.WU.D sign-extends the exact UINT32_MAX result on RV64");
    d.regs().f.st(10, 0xC3E0'0000'0000'0000ull); // -2^63
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 0, 10, 2, 0x61)) && d.regs().x.ld(5) == 0x8000'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.L.D accepts INT64_MIN exactly");
    d.regs().f.st(10, 0x43E0'0000'0000'0000ull); // 2^63
    check(!run_d(r_inst(5, 0, 10, 3, 0x61)) && d.regs().x.ld(5) == 0x8000'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.LU.D converts 2^63 exactly");

    // The predecessor of +2^31 is the largest valid f32 for FCVT.W.S;
    // +2^31 itself is out of range and must saturate with NV.
    s.regs().f.st(10, 0xFFFF'FFFF'4EFF'FFFFull); // 2^31 - 128
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 0, 0x60)) &&
              s.regs().x.ld(5) == 0x0000'0000'7FFF'FF80ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.W.S accepts predecessor of +2^31 exactly without NV");
    s.regs().f.st(10, 0xFFFF'FFFF'4F00'0000ull); // +2^31
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 0, 0x60)) &&
              s.regs().x.ld(5) == 0x0000'0000'7FFF'FFFFull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVT.W.S saturates +2^31 to INT32_MAX and raises NV");

    // The exact signed lower endpoint is valid; the adjacent more-negative
    // FP value saturates with NV for both W source formats.
    s.regs().f.st(10, 0xFFFF'FFFF'CF00'0000ull); // INT32_MIN
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 0, 0x60)) &&
              s.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.W.S accepts INT32_MIN exactly without flags");
    s.regs().f.st(10, 0xFFFF'FFFF'CF00'0001ull); // next f32 below INT32_MIN
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 0, 0x60)) &&
              s.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVT.W.S saturates below INT32_MIN and raises NV");
    d.regs().f.st(10, 0xC1E0'0000'0000'0000ull); // INT32_MIN
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 0, 10, 0, 0x61)) &&
              d.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.W.D accepts INT32_MIN exactly without flags");
    d.regs().f.st(10, 0xC1E0'0000'0000'0001ull); // next f64 below INT32_MIN
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 0, 10, 0, 0x61)) &&
              d.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.W.D rounds adjacent value below INT32_MIN to the endpoint with NX");

    // WU's lower endpoint is zero: negative zero is exact, while the nearest
    // negative values (minimum subnormals) round to zero under RNE with NX.
    s.regs().f.st(10, 0xFFFF'FFFF'8000'0000ull); // -0.0f
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 1, 0x60)) && s.regs().x.ld(5) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.WU.S accepts negative zero exactly without flags");
    s.regs().f.st(10, 0xFFFF'FFFF'8000'0001ull); // -minimum f32 subnormal
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 1, 0x60)) && s.regs().x.ld(5) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.WU.S rounds negative minsub to zero and raises NX only");
    d.regs().f.st(10, 0x8000'0000'0000'0000ull); // -0.0
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 0, 10, 1, 0x61)) && d.regs().x.ld(5) == 0 &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.WU.D accepts negative zero exactly without flags");
    d.regs().f.st(10, 0x8000'0000'0000'0001ull); // -minimum f64 subnormal
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 0, 10, 1, 0x61)) && d.regs().x.ld(5) == 0 &&
              (d.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.WU.D rounds negative minsub to zero and raises NX only");

    s.regs().f.st(10, 0xFFFF'FFFF'7F80'0000ull); // +infinity
    s.regs().f.fcsr = 0x02;
    check(!run_s(r_inst(5, 0, 10, 1, 0x60)) && s.regs().x.ld(5) == 0xFFFF'FFFF'FFFF'FFFFull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x12,
          "FCVT.WU.S saturates positive infinity and accumulates NV");
    s.regs().f.st(10, 0xFFFF'FFFF'BF80'0000ull); // -1.0
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 1, 0x60)) && s.regs().x.ld(5) == 0 &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVT.WU.S saturates a negative finite input to zero and raises NV");
    s.regs().f.st(10, 0xFFFF'FFFF'7FC0'0000ull); // qNaN
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(5, 0, 10, 3, 0x60)) &&
              s.regs().x.ld(5) == 0xFFFF'FFFF'FFFF'FFFFull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVT.LU.S saturates NaN to UINT64_MAX and raises NV");

    d.regs().f.st(10, 0x43F0'0000'0000'0000ull); // 2^64
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(5, 0, 10, 3, 0x61)) && d.regs().x.ld(5) == 0xFFFF'FFFF'FFFF'FFFFull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x10,
          "FCVT.LU.D saturates 2^64 and raises NV");

    // FCVT.S/D.{W,WU,L,LU}; integer type is rs2 and rm remains funct3.
    s.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFFull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 6, 1, 0x68)) &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'4F80'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x01,
          "FCVT.S.WU rounds UINT32_MAX to 2^32 and raises NX");
    s.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFDull);
    s.regs().f.fcsr = 0;
    check(!run_s(r_inst(12, 0, 6, 2, 0x68)) &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'C040'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.S.L converts a negative 64-bit integer");
    s.regs().x.st(6, 0x1'0000'0001ull);
    check(!run_s(r_inst(12, 0, 6, 3, 0x68)) &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'4F80'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x01,
          "FCVT.S.LU rounds 2^32+1 to 2^32 and raises NX");

    d.regs().x.st(6, 0xFFFF'FFFFull);
    d.regs().f.fcsr = 0;
    check(!run_d(r_inst(12, 0, 6, 1, 0x69)) &&
              d.regs().f.ld(12) == 0x41EF'FFFF'FFE0'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.D.WU converts UINT32_MAX exactly");
    d.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFDull);
    check(!run_d(r_inst(12, 0, 6, 2, 0x69)) &&
              d.regs().f.ld(12) == 0xC008'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.D.L converts -3 exactly");
    d.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFFull);
    check(!run_d(r_inst(12, 0, 6, 3, 0x69)) &&
              d.regs().f.ld(12) == 0x43F0'0000'0000'0000ull &&
              (d.regs().f.fcsr & 0x1Fu) == 0x01,
          "FCVT.D.LU rounds UINT64_MAX to 2^64 and raises NX");

    s.regs().x.st(6, 0xFFFF'FFFF'FFFF'FFFFull);
    s.regs().f.fcsr = 0x02;
    check(!run_s(r_inst(12, 0, 6, 3, 0x68)) &&
              s.regs().f.ld(12) == 0xFFFF'FFFF'5F80'0000ull &&
              (s.regs().f.fcsr & 0x1Fu) == 0x03,
          "FCVT.S.LU rounds UINT64_MAX and preserves accrued flags");
}

CVMT_CASE(softfloat_zfa_fli_s_d_all_selectors_and_reserved_fields) {
    constexpr std::uint32_t expected_s[] = {
        0xBF800000u, 0x00800000u, 0x37800000u, 0x38000000u,
        0x3B800000u, 0x3C000000u, 0x3D800000u, 0x3E000000u,
        0x3E800000u, 0x3EA00000u, 0x3EC00000u, 0x3EE00000u,
        0x3F000000u, 0x3F200000u, 0x3F400000u, 0x3F600000u,
        0x3F800000u, 0x3FA00000u, 0x3FC00000u, 0x3FE00000u,
        0x40000000u, 0x40200000u, 0x40400000u, 0x40800000u,
        0x41000000u, 0x41800000u, 0x43000000u, 0x43800000u,
        0x47000000u, 0x47800000u, 0x7F800000u, 0x7FC00000u};
    constexpr std::uint64_t expected_d[] = {
        0xBFF0000000000000ull, 0x0010000000000000ull, 0x3EF0000000000000ull, 0x3F00000000000000ull,
        0x3F70000000000000ull, 0x3F80000000000000ull, 0x3FB0000000000000ull, 0x3FC0000000000000ull,
        0x3FD0000000000000ull, 0x3FD4000000000000ull, 0x3FD8000000000000ull, 0x3FDC000000000000ull,
        0x3FE0000000000000ull, 0x3FE4000000000000ull, 0x3FE8000000000000ull, 0x3FEC000000000000ull,
        0x3FF0000000000000ull, 0x3FF4000000000000ull, 0x3FF8000000000000ull, 0x3FFC000000000000ull,
        0x4000000000000000ull, 0x4004000000000000ull, 0x4008000000000000ull, 0x4010000000000000ull,
        0x4020000000000000ull, 0x4030000000000000ull, 0x4060000000000000ull, 0x4070000000000000ull,
        0x40E0000000000000ull, 0x40F0000000000000ull, 0x7FF0000000000000ull, 0x7FF8000000000000ull};

    machine_zfa_s s{0x4000};
    for (std::uint8_t selector = 0; selector < 32; ++selector) {
        s.regs().pc = 0;
        s.regs().f.fcsr = 0xDB; // Includes reserved frm=6; FLI does not consult or alter frm.
        s.mem().store<std::uint32_t>(0, r_inst(12, 0, selector, 1, 0x78)); // FLI.S
        check(!s.step() && s.regs().f.ld(12) == (0xFFFF'FFFF'0000'0000ull | expected_s[selector]) &&
                  s.regs().pc == 4 && s.regs().f.fcsr == 0xDB,
              std::format("FLI.S selector {} matches its constant and preserves fcsr", selector));
    }

    machine_zfa_d d{0x4000};
    for (std::uint8_t selector = 0; selector < 32; ++selector) {
        d.regs().pc = 0;
        d.regs().f.fcsr = 0xDB;
        d.mem().store<std::uint32_t>(0, r_inst(12, 0, selector, 1, 0x79)); // FLI.D
        check(!d.step() && d.regs().f.ld(12) == expected_d[selector] &&
                  d.regs().pc == 4 && d.regs().f.fcsr == 0xDB,
              std::format("FLI.D selector {} matches its constant and preserves fcsr", selector));
    }

    const auto check_illegal_without_state_change = [](auto& m, std::uint32_t inst, const char* label) {
        m.regs().pc = 0;
        m.regs().f.st(12, 0x0123'4567'89AB'CDEFull);
        m.regs().f.fcsr = 0xDB;
        m.mem().template store<std::uint32_t>(0, inst);
        const auto trap = m.step();
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  m.regs().pc == 0 && m.regs().f.ld(12) == 0x0123'4567'89AB'CDEFull &&
                  m.regs().f.fcsr == 0xDB,
              label);
    };
    check_illegal_without_state_change(s, r_inst(12, 0, 7, 2, 0x78),
                                       "FLI.S rejects reserved rs2=2 without changing state");
    check_illegal_without_state_change(s, r_inst(12, 1, 7, 1, 0x78),
                                       "FLI.S rejects nonzero funct3 without changing state");
    check_illegal_without_state_change(d, r_inst(12, 0, 7, 2, 0x79),
                                       "FLI.D rejects reserved rs2=2 without changing state");
    check_illegal_without_state_change(d, r_inst(12, 1, 7, 1, 0x79),
                                       "FLI.D rejects nonzero funct3 without changing state");
    check_illegal_without_state_change(d, r_inst(12, 0, 7, 1, 0x7A),
                                       "FLI.D rejects a reserved funct7 selector without changing state");
}

CVMT_CASE(softfloat_zfa_fcvtmod_w_d_modulo_and_flags) {
    machine_zfa_d m{0x4000};
    const auto run = [&](std::uint32_t inst) {
        m.regs().pc = 0;
        m.mem().template store<std::uint32_t>(0, inst);
        return m.step();
    };
    const auto fcvtmod = [](std::uint8_t rd = 5) {
        return r_inst(rd, 1, 10, 8, 0x61); // FCVTMOD.W.D, fixed RTZ
    };

    m.regs().f.st(10, 0x41F0'0000'0010'0000ull); // 2^32 + 1
    check(!run(fcvtmod()) && m.regs().x.ld(5) == 1 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVTMOD.W.D keeps low 32 bits of an out-of-range positive result and raises NV");

    m.regs().f.st(10, 0xC1E0'0000'0010'0000ull); // -(2^31 + 0.5)
    m.regs().f.fcsr = 0;
    check(!run(fcvtmod()) && m.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVTMOD.W.D truncates toward zero before modulo and raises NX for an in-range rounded result");

    m.regs().f.st(10, 0x41E0'0000'0000'0000ull); // +2^31
    m.regs().f.fcsr = 0;
    check(!run(fcvtmod()) && m.regs().x.ld(5) == 0xFFFF'FFFF'8000'0000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVTMOD.W.D returns the modulo result for +2^31 and raises NV like FCVT.W.D");

    for (const auto value : {0x7FF0'0000'0000'0000ull, 0x7FF8'0000'0000'1234ull}) {
        m.regs().f.st(10, value); // +infinity or qNaN
        m.regs().f.fcsr = 0;
        check(!run(fcvtmod()) && m.regs().x.ld(5) == 0 &&
                  (m.regs().f.fcsr & 0x1Fu) == 0x10u,
              "FCVTMOD.W.D converts infinity and NaN to zero and raises NV");
    }

    m.regs().f.st(10, 0x3FF8'0000'0000'0000ull); // 1.5
    m.regs().f.fcsr = 0;
    const auto bad_rm = run(r_inst(5, 0, 10, 8, 0x61));
    check(bad_rm && std::holds_alternative<cvm2::illegal_instruction>(*bad_rm) &&
              m.regs().pc == 0 && m.regs().f.fcsr == 0,
          "FCVTMOD.W.D rejects any encoding other than fixed RTZ without changing state");
}
CVMT_CASE(softfloat_zfa_round_aliases_and_zfhmin_conversion_matrix) {
    machine_zfa_s zs{0x4000};
    const auto run_zs = [&](std::uint32_t inst) {
        zs.regs().pc = 0;
        zs.mem().store<std::uint32_t>(0, inst);
        return zs.step();
    };
    // FROUND.S (rs2=4) suppresses NX; FROUNDNX.S (rs2=5) accrues it.
    zs.regs().f.st(10, 0xFFFF'FFFF'4020'0000ull); // 2.5f
    check(!run_zs(r_inst(12, 0, 10, 4, 0x20)) &&
              static_cast<std::uint32_t>(zs.regs().f.ld(12)) == 0x4000'0000u &&
              (zs.regs().f.fcsr & 0x1Fu) == 0,
          "FROUND.S rounds to integer using encoded rm and suppresses NX");
    zs.regs().f.fcsr = 0;
    check(!run_zs(r_inst(12, 0, 10, 5, 0x20)) &&
              static_cast<std::uint32_t>(zs.regs().f.ld(12)) == 0x4000'0000u &&
              (zs.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FROUNDNX.S sets NX when rounding changes a finite input");
    zs.regs().f.st(10, 0xFFFF'FFFF'7FC0'1234ull); // qNaN
    zs.regs().f.fcsr = 0;
    check(!run_zs(r_inst(12, 0, 10, 5, 0x20)) &&
              static_cast<std::uint32_t>(zs.regs().f.ld(12)) == 0x7FC0'0000u &&
              (zs.regs().f.fcsr & 0x1Fu) == 0,
          "FROUNDNX.S canonicalizes qNaN without NX");
    zs.regs().f.st(10, 0xFFFF'FFFF'7F80'0000ull); // +infinity
    zs.regs().f.fcsr = 0;
    check(!run_zs(r_inst(12, 0, 10, 5, 0x20)) &&
              static_cast<std::uint32_t>(zs.regs().f.ld(12)) == 0x7F80'0000u &&
              (zs.regs().f.fcsr & 0x1Fu) == 0,
          "FROUNDNX.S copies infinity unchanged without flags");

    machine_zfa_d zd{0x4000};
    const auto run_zd = [&](std::uint32_t inst) {
        zd.regs().pc = 0;
        zd.mem().store<std::uint32_t>(0, inst);
        return zd.step();
    };
    zd.regs().f.st(10, 0x4004'0000'0000'0000ull); // 2.5
    check(!run_zd(r_inst(12, 4, 10, 5, 0x21)) &&
              zd.regs().f.ld(12) == 0x4008'0000'0000'0000ull &&
              (zd.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FROUNDNX.D applies RMM and raises NX");
    zd.regs().f.st(10, 0xFFF0'0000'0000'0000ull); // -infinity
    zd.regs().f.fcsr = 0;
    check(!run_zd(r_inst(12, 4, 10, 5, 0x21)) &&
              zd.regs().f.ld(12) == 0xFFF0'0000'0000'0000ull &&
              (zd.regs().f.fcsr & 0x1Fu) == 0,
          "FROUNDNX.D copies infinity unchanged without flags");
    zd.regs().f.fcsr = 6u << 5;
    zd.regs().f.st(12, 0x4008'0000'0000'0000ull);
    const auto bad_dynamic = run_zd(r_inst(12, 7, 10, 4, 0x21));
    check(bad_dynamic && std::holds_alternative<cvm2::illegal_instruction>(*bad_dynamic) &&
              zd.regs().pc == 0 && zd.regs().f.ld(12) == 0x4008'0000'0000'0000ull &&
              zd.regs().f.fcsr == (6u << 5),
          "FROUND.D rejects reserved dynamic frm before writeback or flag changes");

    machine_zfhmin zh{0x4000};
    const auto run_zh = [&](std::uint32_t inst) {
        zh.regs().pc = 0;
        zh.mem().store<std::uint32_t>(0, inst);
        return zh.step();
    };
    zh.regs().f.st(10, 0xFFFF'FFFF'3F80'1000ull); // 1 + half an f16 ulp
    check(!run_zh(r_inst(12, 0, 10, 0, 0x22)) &&
              zh.regs().f.ld(12) == 0xFFFF'FFFF'FFFF'3C00ull &&
              (zh.regs().f.fcsr & 0x1Fu) == 0x01u,
          "Zfhmin FCVT.H.S uses RNE and raises NX at a halfway boundary");
    zh.regs().f.fcsr = 0;
    check(!run_zh(r_inst(12, 3, 10, 0, 0x22)) &&
              zh.regs().f.ld(12) == 0xFFFF'FFFF'FFFF'3C01ull &&
              (zh.regs().f.fcsr & 0x1Fu) == 0x01u,
          "Zfhmin FCVT.H.S honors RUP at a halfway boundary");
    zh.regs().f.st(10, 0xFFFF'FFFF'FFFF'3C01ull); // exact f16 1 + 1 ulp
    zh.regs().f.fcsr = 0;
    check(!run_zh(r_inst(12, 0, 10, 2, 0x20)) &&
              zh.regs().f.ld(12) == 0xFFFF'FFFF'3F80'2000ull &&
              (zh.regs().f.fcsr & 0x1Fu) == 0,
          "Zfhmin FCVT.S.H exactly widens adjacent normal f16 value without flags");
    zh.regs().f.st(12, 0xFFFF'FFFF'3F80'0000ull);
    zh.regs().f.fcsr = 0;
    const auto bad_static = run_zh(r_inst(12, 5, 10, 0, 0x22));
    check(bad_static && std::holds_alternative<cvm2::illegal_instruction>(*bad_static) &&
              zh.regs().pc == 0 && zh.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull &&
              zh.regs().f.fcsr == 0,
          "Zfhmin FCVT.H.S rejects reserved rm without changing destination or flags");
}

CVMT_CASE(softfloat_fclass_s_malformed_nan_box_is_canonical_qnan) {
    machine m{0x4000};
    m.regs().f.st(10, 0x0000'0000'7F80'0001ull); // sNaN payload, invalid NaN-box upper half
    m.regs().f.fcsr = 0x02;
    m.mem().store<std::uint32_t>(0, r_inst(5, 1, 10, 0, 0x70)); // FCLASS.S
    check(!m.step(), "FCLASS.S executes on a malformed NaN-boxed register");
    check(m.regs().x.ld(5) == (1ull << 9) && (m.regs().f.fcsr & 0x1Fu) == 0x02,
          "FCLASS.S treats malformed single payload as canonical qNaN without changing flags");

    m.regs().pc = 0;
    m.regs().f.st(10, 0x1234'5678'3F80'0000ull); // finite payload, still invalid NaN-box
    m.mem().store<std::uint32_t>(0, r_inst(5, 1, 10, 0, 0x70));
    check(!m.step(), "FCLASS.S executes on a non-NaN-boxed finite payload");
    check(m.regs().x.ld(5) == (1ull << 9) && (m.regs().f.fcsr & 0x1Fu) == 0x02,
          "FCLASS.S classifies any malformed single payload as qNaN without flags");
}

CVMT_CASE(softfloat_fclass_s_d_reject_nonzero_rs2_precisely) {
    machine s{0x4000};
    s.regs().x.st(5, 0x1234'5678'9ABC'DEF0ull);
    s.mem().store<std::uint32_t>(0, r_inst(5, 1, 10, 1, 0x70)); // FCLASS.S, reserved rs2=1.
    const auto trap_s = s.step();
    check(trap_s && std::holds_alternative<cvm2::illegal_instruction>(*trap_s) &&
              s.regs().pc == 0 && s.regs().x.ld(5) == 0x1234'5678'9ABC'DEF0ull,
          "FCLASS.S rejects nonzero rs2 without advancing PC or changing rd");

    machine_d d{0x4000};
    d.regs().x.st(5, 0xFEDC'BA98'7654'3210ull);
    d.mem().store<std::uint32_t>(0, r_inst(5, 1, 10, 1, 0x71)); // FCLASS.D, reserved rs2=1.
    const auto trap_d = d.step();
    check(trap_d && std::holds_alternative<cvm2::illegal_instruction>(*trap_d) &&
              d.regs().pc == 0 && d.regs().x.ld(5) == 0xFEDC'BA98'7654'3210ull,
          "FCLASS.D rejects nonzero rs2 without advancing PC or changing rd");
}
CVMT_CASE(softfloat_f_d_conversion_rounding_boundaries_and_nan) {
    machine_d m{0x4000};
    const auto run = [&](std::uint32_t inst) {
        m.regs().pc = 0;
        m.mem().template store<std::uint32_t>(0, inst);
        return m.step();
    };

    // FCVT.S.D of 1 + 1/2 ulp: exercise all non-RMM directions and signed behavior.
    m.regs().f.st(10, 0x3FF0'0000'1000'0000ull);
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F80'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D positive halfway uses RNE and raises NX");
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 1, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F80'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D positive halfway uses RTZ and raises NX");
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 2, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F80'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D positive halfway uses RDN and raises NX");
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 3, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F80'0001u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D positive halfway uses RUP and raises NX");

    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 4, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x3F80'0001u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D positive halfway uses RMM away from zero and raises NX");

    m.regs().f.st(10, 0xBFF0'0000'1000'0000ull); // -(1 + half an f32 ulp)
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 4, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0xBF80'0001u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D negative halfway uses RMM away from zero and raises NX");

    // Around 2^-150 (half of the minimum f32 subnormal), adjacent f64 values
    // straddle the RNE/RMM tie; also check the exact minimum subnormal boundary.
    m.regs().f.st(10, 0x368F'FFFF'FFFF'FFFFull); // immediately below 2^-150
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "FCVT.S.D just below half-minsub rounds to zero with UF|NX");
    m.regs().f.st(10, 0x3690'0000'0000'0000ull); // exactly 2^-150
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "FCVT.S.D half-minsub tie uses RNE zero with UF|NX");
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 4, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 1 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "FCVT.S.D half-minsub tie uses RMM minsub with UF|NX");
    m.regs().f.st(10, 0x3690'0000'0000'0001ull); // immediately above 2^-150
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 1 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "FCVT.S.D just above half-minsub rounds to minsub with UF|NX");
    m.regs().f.st(10, 0x369F'FFFF'FFFF'FFFFull); // immediately below 2^-149
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 1 &&
              (m.regs().f.fcsr & 0x1Fu) == 0x03u,
          "FCVT.S.D just below minsub rounds to minsub with UF|NX");
    m.regs().f.st(10, 0x36A0'0000'0000'0000ull); // exactly 2^-149
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 1 &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.S.D exact minsub conversion raises neither UF nor NX");
    m.regs().f.st(10, 0xBFF0'0000'1000'0000ull); // -(1 + half an f32 ulp)
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 2, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0xBF80'0001u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D negative halfway uses RDN away from zero and raises NX");
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 3, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0xBF80'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x01u,
          "FCVT.S.D negative halfway uses RUP toward zero and raises NX");

    m.regs().f.st(10, 0x47F0'0000'0000'0000ull); // finite, above f32 range
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7F80'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x05u,
          "FCVT.S.D overflow returns infinity and raises OF|NX");
    m.regs().f.st(10, 0x7FF0'0000'0000'0001ull); // signaling NaN
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC0'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVT.S.D canonicalizes signaling NaN and raises NV");
    m.regs().f.st(10, 0x7FF8'0000'0000'1234ull); // quiet NaN
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 1, 0x20)) &&
              static_cast<std::uint32_t>(m.regs().f.ld(12)) == 0x7FC0'0000u &&
              (m.regs().f.fcsr & 0x1Fu) == 0,
          "FCVT.S.D canonicalizes quiet NaN without NV");
    m.regs().f.st(10, 0xFFFF'FFFF'7F80'0001ull); // signaling f32 NaN
    m.regs().f.fcsr = 0;
    check(!run(r_inst(12, 0, 10, 0, 0x21)) &&
              m.regs().f.ld(12) == 0x7FF8'0000'0000'0000ull &&
              (m.regs().f.fcsr & 0x1Fu) == 0x10u,
          "FCVT.D.S canonicalizes signaling NaN and raises NV");
}

CVMT_CASE(softfloat_fp_load_store_alignment_fault_precision_and_d_gating) {
    machine_d d{0x4000};
    const auto run_d = [&](std::uint32_t inst) {
        d.regs().pc = 0;
        d.mem().store<std::uint32_t>(0, inst);
        return d.step();
    };

    // Misaligned ordinary FP accesses are supported and transfer their full payload.
    d.regs().x.st(6, 0x101);
    d.mem().store<std::uint32_t>(0x101, 0x3F80'0000u);
    check(!run_d(cvm2::detail::decode::I::encode(0x07, 12, 2, 6, 0)) &&
              d.regs().f.ld(12) == 0xFFFF'FFFF'3F80'0000ull,
          "misaligned FLW loads and NaN-boxes all four bytes");
    d.regs().f.st(12, 0xFFFF'FFFF'4040'0000ull);
    check(!run_d(cvm2::detail::decode::S::encode(0x27, 2, 6, 12, 0)) &&
              d.mem().load<std::uint32_t>(0x101).value == 0x4040'0000u,
          "misaligned FSW stores all four payload bytes");
    d.regs().x.st(6, 0x109);
    d.mem().store<std::uint64_t>(0x109, 0x4008'0000'0000'0000ull);
    check(!run_d(cvm2::detail::decode::I::encode(0x07, 12, 3, 6, 0)) &&
              d.regs().f.ld(12) == 0x4008'0000'0000'0000ull,
          "misaligned FLD loads all eight bytes");
    d.regs().f.st(12, 0xC008'0000'0000'0000ull);
    check(!run_d(cvm2::detail::decode::S::encode(0x27, 3, 6, 12, 0)) &&
              d.mem().load<std::uint64_t>(0x109).value == 0xC008'0000'0000'0000ull,
          "misaligned FSD stores all eight payload bytes");

    // Faulting accesses cross the RAM boundary and report their full width without writeback.
    d.regs().f.st(12, 0x0123'4567'89AB'CDEFull);
    for (const auto& [inst, addr, width, label] : {
             std::tuple{cvm2::detail::decode::I::encode(0x07, 12, 2, 6, 0), 0x3FFDu, 4ull, "FLW"},
             std::tuple{cvm2::detail::decode::I::encode(0x07, 12, 3, 6, 0), 0x3FF9u, 8ull, "FLD"}}) {
        d.regs().x.st(6, addr);
        const auto trap = run_d(inst);
        const auto* fault = trap ? std::get_if<cvm2::memory_fault>(trap.get()) : nullptr;
        check(fault && fault->addr == addr && fault->len == width &&
                  fault->kind == cvm2::memory_fault::access::load &&
                  d.regs().pc == 0 && d.regs().f.ld(12) == 0x0123'4567'89AB'CDEFull,
              std::format("{} fault reports exact address/width/kind and preserves PC/destination", label));
    }
    d.regs().f.st(12, 0xA1B2'C3D4'E5F6'0718ull);
    for (const auto& [inst, addr, width, label] : {
             std::tuple{cvm2::detail::decode::S::encode(0x27, 2, 6, 12, 0), 0x3FFDu, 4ull, "FSW"},
             std::tuple{cvm2::detail::decode::S::encode(0x27, 3, 6, 12, 0), 0x3FF9u, 8ull, "FSD"}}) {
        d.regs().x.st(6, addr);
        d.mem().store<std::uint64_t>(0x3FF8, 0xDEAD'BEEF'1234'5678ull);
        const auto trap = run_d(inst);
        const auto* fault = trap ? std::get_if<cvm2::memory_fault>(trap.get()) : nullptr;
        check(fault && fault->addr == addr && fault->len == width &&
                  fault->kind == cvm2::memory_fault::access::store && d.regs().pc == 0 &&
                  d.mem().load<std::uint64_t>(0x3FF8).value == 0xDEAD'BEEF'1234'5678ull,
              std::format("{} fault reports exact address/width/kind and preserves memory/PC", label));
    }

    machine f_only{0x4000};
    f_only.regs().x.st(6, 0x100);
    f_only.regs().f.st(12, 0x0123'4567'89AB'CDEFull);
    f_only.mem().store<std::uint32_t>(0x100, 0xDEAD'BEEFu);
    for (const auto inst : {
             cvm2::detail::decode::I::encode(0x07, 12, 3, 6, 0), // FLD
             cvm2::detail::decode::S::encode(0x27, 3, 6, 12, 0), // FSD
             r_inst(12, 0, 10, 0, 0x21)                         // FCVT.D.S
         }) {
        f_only.regs().pc = 0;
        f_only.mem().store<std::uint32_t>(0, inst);
        const auto trap = f_only.step();
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
                  f_only.regs().pc == 0 && f_only.regs().f.ld(12) == 0x0123'4567'89AB'CDEFull &&
                  f_only.mem().load<std::uint32_t>(0x100).value == 0xDEAD'BEEFu,
              "FLD/FSD and FCVT.D.S trap without D and preserve architectural state");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
