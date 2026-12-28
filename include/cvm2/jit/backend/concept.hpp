#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>

#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit {

template <typename E>
concept jit_emitter = requires(E& e) {
    { e.bytes().size() } -> std::convertible_to<std::size_t>;
    e.bytes().data();
    { e.size() } -> std::convertible_to<std::size_t>;
    e.prologue(std::size_t{}, std::size_t{});
    e.exit_stub(std::size_t{}, std::size_t{}, std::size_t{}, std::uint64_t{});
    e.set_va_context(std::size_t{});
    e.set_guest_offset(std::uint64_t{});
};

template <typename B>
concept jit_backend = requires {
    typename B::emitter_type;
} && jit_emitter<typename B::emitter_type> && requires(
    typename B::emitter_type& e,
    const frontend::riscv::decoded_instruction& instruction) {
    { B::emit_instruction(e, instruction) } -> std::convertible_to<bool>;
};

} // namespace cvm2::jit
