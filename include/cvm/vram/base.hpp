#pragma once

/// 裸模式：虚拟地址即物理地址，没有翻译，也不持有翻译上下文。
/// 未启用分页时，分页相关的一切在编译期整段消失。

#include <cstdint>
#include <type_traits>

#include "cvm/trap.hpp"
#include "cvm/vram/storage.hpp"

namespace cvm::detail::vram {

    class base : public storage {
    public:
        /// 没有翻译上下文；对外类型用它决定要不要暴露设置上下文的能力
        static constexpr bool has_ctx = false;

        using storage::storage;
        using storage::load_phys;
        using storage::store_phys;

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load(std::uint64_t va) const {
            return load_phys<T>(va);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        [[gnu::always_inline]] trap_ptr store(std::uint64_t va, T value) {
            return store_phys<T>(va, value);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> fetch(std::uint64_t va) const {
            return load_phys<T>(va);
        }

        /// 虚拟地址转物理地址，不动内存。裸模式下恒等；保留集按物理地址记账，靠它取值
        static constexpr phys_result phys_of(std::uint64_t va, page_fault::access) noexcept {
            return ok_phys(va);
        }
    };

} // namespace cvm::detail::vram
