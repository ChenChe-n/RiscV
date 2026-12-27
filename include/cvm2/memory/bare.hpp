#pragma once

/// 裸模式：虚拟地址即物理地址，没有翻译，也不持有翻译上下文。
/// 未启用分页时，分页相关的一切在编译期整段消失。
///
/// Protect 是保护策略，与翻译无关：裸模式照样可能装保护条目。

#include <cstdint>
#include <type_traits>

#include "cvm2/core/port.hpp"
#include "cvm2/core/trap.hpp"
#include "cvm2/memory/pmp.hpp"
#include "cvm2/memory/storage.hpp"

namespace cvm2::detail::memory {

    template <class Protect = no_protect, class Window = no_window,
              class Debug = ::cvm2::detail::debug::no_debug_state>
    class base : public storage<Protect, Window> {
        using debug_ptr = std::conditional_t<Debug::has_memory, Debug*,
                                             ::cvm2::detail::debug::no_debug_pointer>;

    public:
        /// 没有翻译上下文；对外类型用它决定要不要暴露设置上下文的能力
        static constexpr bool has_ctx = false;

        using storage<Protect, Window>::storage;
        using storage<Protect, Window>::load_code;
        using storage<Protect, Window>::load_phys;
        using storage<Protect, Window>::store_phys;

        void set_debug(Debug* debug) noexcept {
            debug_ = debug;
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load(std::uint64_t va) const {
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.loads;
                debug_->memory.value.load_bytes += sizeof(T);
            }
            return this->template load_phys<T>(va);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE trap_ptr store(std::uint64_t va, T value) {
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.stores;
                debug_->memory.value.store_bytes += sizeof(T);
            }
            return this->template store_phys<T>(va, value);
        }

        /// 取指走保护层的取指一侧：它按取指的有效特权级判，与数据访问分开
        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> fetch(std::uint64_t va) const {
            if constexpr (Debug::has_memory) {
                ++debug_->memory.value.fetches;
                debug_->memory.value.fetch_bytes += sizeof(T);
            }
            return this->template load_code<T>(va);
        }

    private:
        CVM_NO_UNIQUE_ADDRESS debug_ptr debug_{};

    public:
        /// 虚拟地址转物理地址，不动内存。裸模式下恒等；保留集按物理地址记账，靠它取值
        static constexpr phys_result phys_of(std::uint64_t va, page_fault::access) noexcept {
            return ok_phys(va);
        }
    };

} // namespace cvm2::detail::memory
