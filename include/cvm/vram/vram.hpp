#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>

#include "cvm/trap.hpp"

namespace cvm {

    /// 客户机物理内存：一整块连续映射，访存就是一次 memcpy
    /// 越界一律抛 memory_fault，热路径不承担返回值判断
    class vram {
        static_assert(std::endian::native == std::endian::little,
                      "vram: RISC-V 为小端，宿主也须小端");

    public:
        /// 分配 size 字节，零初始化
        /// 大内存建议换成 mmap / VirtualAlloc，让物理页按需提交
        explicit vram(std::uint64_t size)
            : size_(size) {
            if (size > std::numeric_limits<std::size_t>::max())
                throw std::length_error("vram: 超出宿主可寻址范围");
            data_ = std::make_unique<std::byte[]>(static_cast<std::size_t>(size));
        }

        std::uint64_t size() const noexcept {
            return size_;
        }

        /// 整块视图，用于加载镜像与快照
        std::span<std::byte> bytes() noexcept {
            return {data_.get(), static_cast<std::size_t>(size_)};
        }

        /// [addr, addr + len) 是否完整落在内存内；先判 addr 避免下溢
        constexpr bool in_range(std::uint64_t addr, std::uint64_t len) const noexcept {
            return addr <= size_ && len <= size_ - addr;
        }

        /// 读一个 T
        template <class T>
            requires std::is_trivially_copyable_v<T>
        T load(std::uint64_t addr) const {
            if (!in_range(addr, sizeof(T)))
                throw memory_fault(addr, sizeof(T), false);
            T v;
            std::memcpy(&v, data_.get() + static_cast<std::size_t>(addr), sizeof(T));
            return v;
        }

        /// 写一个 T
        template <class T>
            requires std::is_trivially_copyable_v<T>
        void store(std::uint64_t addr, T value) {
            if (!in_range(addr, sizeof(T)))
                throw memory_fault(addr, sizeof(T), true);
            std::memcpy(data_.get() + static_cast<std::size_t>(addr), &value, sizeof(T));
        }

        /// 任意长度的字节块
        void read(std::uint64_t addr, void* buf, std::uint64_t len) const {
            if (!in_range(addr, len))
                throw memory_fault(addr, len, false);
            std::memcpy(buf, data_.get() + static_cast<std::size_t>(addr), static_cast<std::size_t>(len));
        }

        void write(std::uint64_t addr, const void* buf, std::uint64_t len) {
            if (!in_range(addr, len))
                throw memory_fault(addr, len, true);
            std::memcpy(data_.get() + static_cast<std::size_t>(addr), buf, static_cast<std::size_t>(len));
        }

    private:
        std::unique_ptr<std::byte[]> data_;
        std::uint64_t                size_ = 0;
    };

} // namespace cvm
