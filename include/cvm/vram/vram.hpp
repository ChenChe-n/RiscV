#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <sys/mman.h>
#endif

#include "cvm/trap.hpp"

namespace cvm {

    /// 客户机物理内存：一整块连续映射，访存就是一次 memcpy
    /// 越界一律抛 memory_fault，热路径不承担返回值判断
    ///
    /// 分配走按需提交的虚拟内存（mmap / VirtualAlloc），因此 size 可以远超
    /// 物理内存：riscv-tests 的代码段在 0x8000_0000，需要 2 GiB 以上地址空间，
    /// 实际只碰前面几十 KiB，物理页按访问逐张提交。
    class vram {
        static_assert(std::endian::native == std::endian::little,
                      "vram: RISC-V 为小端，宿主也须小端");

    public:
        /// 预留 size 字节地址空间，内容为零
        explicit vram(std::uint64_t size)
            : data_(reserve(size)), size_(size) {}

        vram(const vram&)            = delete;
        vram& operator=(const vram&) = delete;

        vram(vram&& other) noexcept
            : data_(other.data_), size_(other.size_) {
            other.data_ = nullptr;
            other.size_ = 0;
        }
        vram& operator=(vram&& other) noexcept {
            if (this != &other) {
                release(data_, size_);
                data_       = other.data_;
                size_       = other.size_;
                other.data_ = nullptr;
                other.size_ = 0;
            }
            return *this;
        }

        ~vram() {
            release(data_, size_);
        }

        std::uint64_t size() const noexcept {
            return size_;
        }

        /// 整块视图，用于加载镜像与快照
        std::span<std::byte> bytes() noexcept {
            return {data_, static_cast<std::size_t>(size_)};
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
            std::memcpy(&v, data_ + static_cast<std::size_t>(addr), sizeof(T));
            return v;
        }

        /// 写一个 T
        template <class T>
            requires std::is_trivially_copyable_v<T>
        void store(std::uint64_t addr, T value) {
            if (!in_range(addr, sizeof(T)))
                throw memory_fault(addr, sizeof(T), true);
            std::memcpy(data_ + static_cast<std::size_t>(addr), &value, sizeof(T));
        }

        /// 任意长度的字节块
        void read(std::uint64_t addr, void* buf, std::uint64_t len) const {
            if (!in_range(addr, len))
                throw memory_fault(addr, len, false);
            std::memcpy(buf, data_ + static_cast<std::size_t>(addr), static_cast<std::size_t>(len));
        }

        void write(std::uint64_t addr, const void* buf, std::uint64_t len) {
            if (!in_range(addr, len))
                throw memory_fault(addr, len, true);
            std::memcpy(data_ + static_cast<std::size_t>(addr), buf, static_cast<std::size_t>(len));
        }

    private:
        static std::byte* reserve(std::uint64_t size);
        static void       release(std::byte* p, std::uint64_t size) noexcept;

        std::byte*    data_ = nullptr;
        std::uint64_t size_ = 0;
    };

    inline std::byte* vram::reserve(std::uint64_t size) {
        if (size == 0)
            return nullptr;
        if (size > std::numeric_limits<std::size_t>::max())
            throw std::length_error("vram: 超出宿主可寻址范围");

        const auto n = static_cast<std::size_t>(size);
#if defined(_WIN32)
        void* p = ::VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
        void* p = ::mmap(nullptr, n, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS
#if defined(MAP_NORESERVE)
                             | MAP_NORESERVE
#endif
                         ,
                         -1, 0);
        if (p == MAP_FAILED)
            p = nullptr;
#endif
        if (p == nullptr)
            throw std::bad_alloc();
        return static_cast<std::byte*>(p);
    }

    inline void vram::release(std::byte* p, std::uint64_t size) noexcept {
        if (p == nullptr)
            return;
#if defined(_WIN32)
        ::VirtualFree(p, 0, MEM_RELEASE);
#else
        ::munmap(p, static_cast<std::size_t>(size));
#endif
    }

} // namespace cvm
