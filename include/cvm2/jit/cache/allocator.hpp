#pragma once

/// JIT 代码段分配器：按 64B 起步、2 倍递增的大小类管理；每个大小类拥有独立的
/// 双映射虚拟段（bump 指针 + 空闲槽回收表），段满时追加新段，不设大小上限。
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "cvm2/jit/cache/code_memory.hpp"

namespace cvm2::jit {

    class jit_code_allocator {
    public:
        struct slot {
            std::byte* rw      = nullptr;
            std::byte* rx      = nullptr;
            std::size_t capacity = 0;

            bool valid() const noexcept { return rw != nullptr && rx != nullptr && capacity != 0; }
        };

        explicit jit_code_allocator(code_memory_ops mem = make_host_code_memory(),
                                    std::size_t arena_bytes = 0)
            : mem_(mem), arena_bytes_(arena_bytes ? arena_bytes : mem.arena_reserve_bytes) {}

        jit_code_allocator(const jit_code_allocator&)            = delete;
        jit_code_allocator& operator=(const jit_code_allocator&) = delete;

        ~jit_code_allocator() {
            for (auto& cls : classes_) {
                for (auto& a : cls.arenas) {
                    if (a.rw != nullptr)
                        mem_.release(mem_.self, a.rw, a.rx, a.bytes);
                }
            }
        }

        /// 按请求字节数选最小可用大小类并分配一个槽
        slot allocate(std::size_t bytes) {
            if (!mem_.attached() || bytes == 0)
                return {};
            const unsigned cls = class_for(bytes);
            return allocate_class(cls);
        }

        /// 扩容搬迁：分配到更大的大小类、复制旧机器码、归还旧槽。
        slot relocate(const slot& old, std::size_t min_bytes) {
            if (!old.valid())
                return allocate(min_bytes);
            const unsigned old_cls = class_for(old.capacity - 1);
            const unsigned new_cls = class_for(min_bytes > old.capacity ? min_bytes : old.capacity * 2);
            slot next = allocate_class(new_cls > old_cls ? new_cls : old_cls + 1);
            if (!next.valid())
                return {};
            std::memcpy(next.rw, old.rw, old.capacity);
            release(old);
            return next;
        }

        void release(slot s) {
            if (!s.valid())
                return;
            const unsigned cls = class_for(s.capacity - 1);
            if (cls >= classes_.size())
                return;
            auto& st = classes_[cls];
            for (std::size_t ai = 0; ai < st.arenas.size(); ++ai) {
                auto& a = st.arenas[ai];
                if (a.rw == nullptr)
                    continue;
                const auto addr = reinterpret_cast<std::uintptr_t>(s.rw);
                const auto base = reinterpret_cast<std::uintptr_t>(a.rw);
                if (addr >= base && addr - base <= a.bytes &&
                    s.capacity <= a.bytes - static_cast<std::size_t>(addr - base)) {
                    const auto off = static_cast<std::size_t>(addr - base);
                    const auto cap = capacity_of(cls);
                    if (s.capacity != cap || off % cap != 0 || off >= a.bump ||
                        s.rx != a.rx + off)
                        return;
                    const auto slot_index = off / cap;
                    const auto word_index = slot_index / 64;
                    const auto bit = std::uint64_t{1} << (slot_index % 64);
                    if (word_index >= a.live_slots.size() ||
                        (a.live_slots[word_index] & bit) == 0)
                        return;
                    st.free_slots.emplace_back(ai, off);
                    a.live_slots[slot_index / 64] &= ~bit;
                    if (st.allocated != 0)
                        --st.allocated;
                    return;
                }
            }
        }

        void flush(const slot& s, std::size_t len) const noexcept {
            if (s.valid() && len != 0)
                mem_.flush(mem_.self, s.rx, len ? len : s.capacity);
        }

        void flush_range(const slot& s, std::size_t offset, std::size_t len) const noexcept {
            if (!s.valid() || len == 0 || offset > s.capacity || len > s.capacity - offset)
                return;
            mem_.flush(mem_.self, s.rx + offset, len);
        }

        std::size_t arena_bytes() const noexcept { return arena_bytes_; }
        std::size_t arena_count() const noexcept {
            std::size_t n = 0;
            for (auto& c : classes_)
                n += c.arenas.size();
            return n;
        }
        std::size_t allocated_slots() const noexcept {
            std::size_t n = 0;
            for (auto& c : classes_)
                n += c.allocated;
            return n;
        }

        static constexpr std::size_t min_class_bytes = 64;

    private:
        struct arena {
            std::byte* rw    = nullptr;
            std::byte* rx    = nullptr;
            std::size_t bytes = 0;
            std::size_t bump  = 0;
            // One bit per slot allocated from this arena. This makes repeated
            // release detection O(1), independent of the free-list length.
            std::vector<std::uint64_t> live_slots;
        };
        struct class_state {
            std::vector<arena>                         arenas;
            std::vector<std::pair<std::size_t, std::size_t>> free_slots;
            std::size_t                                allocated = 0;
        };

        static unsigned class_for(std::size_t bytes) noexcept {
            std::size_t cap = min_class_bytes;
            unsigned cls = 0;
            while (cap < bytes) {
                cap <<= 1;
                ++cls;
            }
            return cls;
        }
        static std::size_t capacity_of(unsigned cls) noexcept {
            return min_class_bytes << cls;
        }

        slot allocate_class(unsigned cls) {
            if (cls >= 64)
                return {};
            if (classes_.size() <= cls)
                classes_.resize(cls + 1);
            auto& st = classes_[cls];
            const std::size_t cap = capacity_of(cls);
            if (!st.free_slots.empty()) {
                auto [ai, off] = st.free_slots.back();
                st.free_slots.pop_back();
                auto& a = st.arenas[ai];
                const auto slot_index = off / cap;
                a.live_slots[slot_index / 64] |= std::uint64_t{1} << (slot_index % 64);
                ++st.allocated;
                return {a.rw + off, a.rx + off, cap};
            }
            if (!st.arenas.empty()) {
                auto& a = st.arenas.back();
                if (a.bump + cap <= a.bytes) {
                    const std::size_t off = a.bump;
                    const auto slot_index = off / cap;
                    if (a.live_slots.size() <= slot_index / 64)
                        a.live_slots.resize(slot_index / 64 + 1);
                    a.live_slots[slot_index / 64] |= std::uint64_t{1} << (slot_index % 64);
                    a.bump += cap;
                    ++st.allocated;
                    return {a.rw + off, a.rx + off, cap};
                }
            }
            if (arena_bytes_ < cap)
                return {};
            void* rw = nullptr;
            void* rx = nullptr;
            if (!mem_.reserve(mem_.self, arena_bytes_, &rw, &rx))
                return {};
            arena next{static_cast<std::byte*>(rw), static_cast<std::byte*>(rx),
                       arena_bytes_, cap, {1}};
            next.live_slots[0] = 1;
            try {
                st.arenas.push_back(std::move(next));
            } catch (...) {
                mem_.release(mem_.self, rw, rx, arena_bytes_);
                throw;
            }
            ++st.allocated;
            return {static_cast<std::byte*>(rw), static_cast<std::byte*>(rx), cap};
        }

        code_memory_ops mem_;
        std::size_t    arena_bytes_ = 0;
        std::vector<class_state> classes_;
    };

} // namespace cvm2::jit
