#pragma once

#include <atomic>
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

    /// 客户机物理内存：一整块连续映射，访存就是一次对齐的原子读/写
    /// 越界一律抛 memory_fault，热路径不承担返回值判断
    ///
    /// 线程模型：多 hart 并行时，客户机的 load / store 走 atomic_ref，是良定义的
    /// 原子访问；read / write / bytes 是宿主视图（装载镜像、取快照），
    /// 不得与运行中的 hart 并发。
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

        /// 自然对齐且整段在内存内。两个判断合成一次无分支计算：减法下溢时
        /// 最高位为 1，直接或进同一个结果——热路径因此只剩一个分支
        constexpr bool access_ok(std::uint64_t addr, std::uint64_t len) const noexcept {
            return ((addr & (len - 1)) | ((size_ - addr - len) >> 63)) == 0;
        }

        /// 读一个 T。
        /// 自然对齐的访问走 atomic_ref(relaxed)：RISC-V 要求对齐访问是单拷贝原子的，
        /// 多 hart 并行时这也是消除 C++ 数据竞争的唯一手段。x86 上它就是一条 mov。
        /// 越界与未对齐都走慢路径：越界抛异常，未对齐退回 memcpy 按非原子处理
        /// （规范允许未对齐访问不原子，两边撕裂是合法的）
        template <class T>
            requires std::is_trivially_copyable_v<T>
        T load(std::uint64_t addr) const {
            if (!access_ok(addr, sizeof(T))) [[unlikely]] {
                if (!in_range(addr, sizeof(T)))
                    throw memory_fault(addr, sizeof(T), false);
                T v;
                std::memcpy(&v, data_ + static_cast<std::size_t>(addr), sizeof(T));
                return v;
            }
            return std::atomic_ref<T>(*reinterpret_cast<T*>(data_ + static_cast<std::size_t>(addr)))
                .load(std::memory_order_relaxed);
        }

        /// 写一个 T；对齐与越界的判定同 load
        template <class T>
            requires std::is_trivially_copyable_v<T>
        [[gnu::always_inline]] void store(std::uint64_t addr, T value) {
            if (!access_ok(addr, sizeof(T))) [[unlikely]] {
                if (!in_range(addr, sizeof(T)))
                    throw memory_fault(addr, sizeof(T), true);
                std::memcpy(data_ + static_cast<std::size_t>(addr), &value, sizeof(T));
                return;
            }
            std::atomic_ref<T>(*reinterpret_cast<T*>(data_ + static_cast<std::size_t>(addr)))
                .store(value, std::memory_order_relaxed);
        }

        /// 调用方已保证自然对齐时的读：省掉热路径上的对齐判断。
        /// 越界仍要判——取指地址本来就是客户机给的
        template <class T>
            requires std::is_trivially_copyable_v<T>
        T load_aligned(std::uint64_t addr) const {
            if (!in_range(addr, sizeof(T))) [[unlikely]]
                throw memory_fault(addr, sizeof(T), false);
            return std::atomic_ref<T>(*reinterpret_cast<T*>(data_ + static_cast<std::size_t>(addr)))
                .load(std::memory_order_relaxed);
        }

        /// T 的引用，供原子读改写（AMO）用；调用方负责保证自然对齐
        template <class T>
            requires std::is_trivially_copyable_v<T>
        T& ref(std::uint64_t addr) {
            if (!in_range(addr, sizeof(T)))
                throw memory_fault(addr, sizeof(T), true);
            return *reinterpret_cast<T*>(data_ + static_cast<std::size_t>(addr));
        }

        /// 任意长度的字节块；宿主视图，不得与运行中的 hart 并发
        void read(std::uint64_t addr, void* buf, std::uint64_t len) const {
            if (!in_range(addr, len))
                throw memory_fault(addr, len, false);
            std::memcpy(buf, data_ + static_cast<std::size_t>(addr), static_cast<std::size_t>(len));
        }

        /// 任意长度的字节块；宿主视图，不得与运行中的 hart 并发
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
