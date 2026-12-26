// RVA23U64 Zicclsm: exercise ordinary RV64I unaligned loads/stores via handlers.
// Build: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/zicclsm.cpp -o zicclsm

#include <array>
#include <cstdint>
#include <cstdio>
#include <format>

#include "cvm/cvm.hpp"
#include "../framework/framework.hpp"

namespace {
    namespace enc = cvm::detail::decode;
    namespace isa = cvm::isa;
    using cvmtest::check;

    using base_cpu_type = cvm::vcpu<isa::rv64i>;
    using cpu_type = cvm::vcpu<isa::rv64i, isa::zicclsm>;
    using atomic_cpu_type = cvm::vcpu<isa::rv64i, isa::a, isa::zicclsm>;
    using atomic_mem_type = atomic_cpu_type::vram_t;
    using atomic_io_type = atomic_cpu_type::vio_t;
    using regs_type = cpu_type::regs_t;
    using mem_type = cpu_type::vram_t;
    using io_type = cpu_type::vio_t;

    constexpr std::uint64_t base_addr = 0x1000;
    constexpr std::uint8_t base_reg = 1;
    constexpr std::uint8_t data_reg = 2;
    constexpr std::uint8_t result_reg = 3;

    template <class Handler>
    void do_load(regs_type& regs, mem_type& mem, io_type& io, std::uint64_t address,
                 std::uint8_t funct3) {
        regs.pc = 0x800;
        regs.x.st(base_reg, address);
        const auto inst = enc::I::encode(0x03, result_reg, funct3, base_reg, 0);
        check(!Handler::exec(regs, mem, io, inst), "load handler should complete");
        check(regs.pc == 0x804, "load advances PC by four bytes");
    }

    template <class Handler>
    void do_store(regs_type& regs, mem_type& mem, io_type& io, std::uint64_t address,
                  std::uint8_t funct3, std::uint64_t value) {
        regs.pc = 0x800;
        regs.x.st(base_reg, address);
        regs.x.st(data_reg, value);
        const auto inst = enc::S::encode(0x23, funct3, base_reg, data_reg, 0);
        check(!Handler::exec(regs, mem, io, inst), "store handler should complete");
        check(regs.pc == 0x804, "store advances PC by four bytes");
    }

    template <std::size_t N>
    void seed_bytes(mem_type& mem, std::uint64_t address, const std::array<std::uint8_t, N>& bytes) {
        for (std::size_t i = 0; i < N; ++i)
            check(!mem.template store<std::uint8_t>(address + i, bytes[i]), "seed byte write");
    }

    template <std::size_t N>
    void check_bytes(const mem_type& mem, std::uint64_t address,
                     const std::array<std::uint8_t, N>& expected, const char* label) {
        for (std::size_t i = 0; i < N; ++i) {
            const auto got = mem.template load<std::uint8_t>(address + i);
            check(!got.err, "read stored byte");
            check(got.value == expected[i],
                  std::format("{}: byte {} should be {:#04x}, got {:#04x}", label, i, expected[i], got.value));
        }
    }

    template <class Handler>
    void load_case(std::uint64_t address, std::uint8_t funct3,
                   const std::array<std::uint8_t, 8>& bytes,
                   std::uint64_t expected, const char* label) {
        regs_type regs{};
        mem_type mem{0x4000};
        io_type io{};
        seed_bytes(mem, address, bytes);
        do_load<Handler>(regs, mem, io, address, funct3);
        check(regs.x.ld(result_reg) == expected,
              std::format("{}: exact little-endian/sign-extended value mismatch", label));
    }

    template <class Handler, std::size_t N>
    void store_case(std::uint64_t address, std::uint8_t funct3, std::uint64_t value,
                    const std::array<std::uint8_t, N>& expected, const char* label) {
        regs_type regs{};
        mem_type mem{0x4000};
        io_type io{};
        do_store<Handler>(regs, mem, io, address, funct3, value);
        check_bytes(mem, address, expected, label);
    }
} // namespace


CVMT_CASE(zicclsm_marker_has_no_runtime_state) {
    static_assert(sizeof(base_cpu_type::regs_t) == sizeof(cpu_type::regs_t));
    static_assert(sizeof(base_cpu_type::inst_map) == sizeof(cpu_type::inst_map));
    check(true, "Zicclsm documents the platform guarantee without adding runtime state");
}
CVMT_CASE(zicclsm_unaligned_loads) {
    // Addresses cross their natural alignment boundary. Bytes are explicitly seeded
    // low-to-high, so the expected results verify little-endian assembly and sign extension.
    constexpr std::array<std::uint8_t, 8> b16{0x81, 0xFE, 0, 0, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 8> b32{0x12, 0x34, 0xFE, 0x80, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 8> b64{0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xFE};
    load_case<cvm::detail::exec::rv64i::lh>(base_addr + 1, 1, b16, 0xFFFFFFFFFFFFFE81ull, "LH");
    load_case<cvm::detail::exec::rv64i::lw>(base_addr + 1, 2, b32, 0xFFFFFFFF80FE3412ull, "LW");
    load_case<cvm::detail::exec::rv64i::ld>(base_addr + 1, 3, b64, 0xFECDAB8967452301ull, "LD");
}

CVMT_CASE(zicclsm_unaligned_stores) {
    store_case<cvm::detail::exec::rv64i::sh>(base_addr + 1, 1, 0xA1B2,
                                              std::array<std::uint8_t, 2>{0xB2, 0xA1}, "SH");
    store_case<cvm::detail::exec::rv64i::sw>(base_addr + 1, 2, 0xA1B2C3D4,
                                              std::array<std::uint8_t, 4>{0xD4, 0xC3, 0xB2, 0xA1}, "SW");
    store_case<cvm::detail::exec::rv64i::sd>(base_addr + 1, 3, 0x0123456789ABCDEFull,
                                              std::array<std::uint8_t, 8>{0xEF, 0xCD, 0xAB, 0x89,
                                                                          0x67, 0x45, 0x23, 0x01}, "SD");
}

CVMT_CASE(zicclsm_does_not_relax_atomic_alignment) {
    // Zicclsm's misaligned-access guarantee covers ordinary loads and stores.
    // The same address remains illegal for LR/AMO, which retain A's natural
    // alignment requirement; software emulation is not required for atomics.
    constexpr std::uint64_t address = base_addr + 1;
    atomic_cpu_type::regs_t regs{};
    atomic_mem_type mem{0x4000};
    atomic_io_type io{};

    mem.template store<std::uint64_t>(address, 0x0102030405060708ull);
    regs.pc = 0x800;
    regs.x.st(base_reg, address);
    const auto ld = enc::I::encode(0x03, result_reg, 3, base_reg, 0);
    check(!cvm::detail::exec::rv64i::ld::exec(regs, mem, io, ld) &&
              regs.x.ld(result_reg) == 0x0102030405060708ull,
          "Zicclsm permits an unaligned ordinary LD from RAM");

    regs.pc = 0x800;
    regs.x.st(base_reg, address);
    const auto lr_d = enc::R::encode(0x2F, result_reg, 3, base_reg, 0, 0x08);
    auto trap = cvm::detail::exec::execute(atomic_cpu_type::inst_map, regs, mem, io, lr_d);
    check(trap && std::holds_alternative<cvm::misaligned_access>(*trap),
          "Zicclsm does not make an unaligned LR.D legal");
    if (trap && std::holds_alternative<cvm::misaligned_access>(*trap)) {
        const auto& fault = std::get<cvm::misaligned_access>(*trap);
        check(fault.addr == address && fault.len == 8 && !fault.store,
              "unaligned LR.D reports its address, width, and load direction");
    }

    regs.pc = 0x800;
    regs.x.st(base_reg, address);
    regs.x.st(data_reg, 1);
    const auto amoadd_d = enc::R::encode(0x2F, result_reg, 3, base_reg, data_reg, 0x00);
    trap = cvm::detail::exec::execute(atomic_cpu_type::inst_map, regs, mem, io, amoadd_d);
    check(trap && std::holds_alternative<cvm::misaligned_access>(*trap),
          "Zicclsm does not make an unaligned AMOADD.D legal");
    if (trap && std::holds_alternative<cvm::misaligned_access>(*trap)) {
        const auto& fault = std::get<cvm::misaligned_access>(*trap);
        check(fault.addr == address && fault.len == 8 && fault.store,
              "unaligned AMOADD.D reports its address, width, and store direction");
    }
}

CVMT_CASE(zicclsm_page_crossing) {
    // Each access straddles the 4 KiB page boundary and is also naturally unaligned.
    constexpr std::array<std::uint8_t, 8> b16{0x34, 0xF2, 0, 0, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 8> b32{0x78, 0x56, 0x34, 0xF2, 0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 8> b64{0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0xF1};
    load_case<cvm::detail::exec::rv64i::lh>(0x0FFF, 1, b16, 0xFFFFFFFFFFFFF234ull, "LH across page");
    load_case<cvm::detail::exec::rv64i::lw>(0x0FFE, 2, b32, 0xFFFFFFFFF2345678ull, "LW across page");
    load_case<cvm::detail::exec::rv64i::ld>(0x0FF9, 3, b64, 0xF123456789ABCDEFll, "LD across page");

    store_case<cvm::detail::exec::rv64i::sh>(0x0FFF, 1, 0xCAFE,
                                              std::array<std::uint8_t, 2>{0xFE, 0xCA}, "SH across page");
    store_case<cvm::detail::exec::rv64i::sw>(0x0FFE, 2, 0x89ABCDEF,
                                              std::array<std::uint8_t, 4>{0xEF, 0xCD, 0xAB, 0x89}, "SW across page");
    store_case<cvm::detail::exec::rv64i::sd>(0x0FF9, 3, 0x0123456789ABCDEFull,
                                              std::array<std::uint8_t, 8>{0xEF, 0xCD, 0xAB, 0x89,
                                                                          0x67, 0x45, 0x23, 0x01}, "SD across page");
}

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
