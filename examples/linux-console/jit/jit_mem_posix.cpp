// POSIX/Linux 平台的 JIT 代码内存绑定：memfd 大稀疏文件 + 两次 mmap 共享映射。
#ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>

#include "cvm2/jit/cache/code_memory.hpp"

namespace cvm2::jit {
namespace {

    bool reserve_impl(void*, std::size_t bytes, void** rw, void** rx) {
        if (bytes == 0 || bytes > (std::size_t{1} << 40))
            return false;
        const int fd = memfd_create("cvm-jit-code", MFD_CLOEXEC);
        if (fd < 0)
            return false;
        if (ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
            close(fd);
            return false;
        }
        void* w = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        void* x = w == MAP_FAILED ? nullptr
                                  : mmap(nullptr, bytes, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
        if (w == MAP_FAILED)
            w = nullptr;
        if (x == MAP_FAILED)
            x = nullptr;
        close(fd);
        if (w == nullptr || x == nullptr) {
            if (w != nullptr)
                munmap(w, bytes);
            if (x != nullptr)
                munmap(x, bytes);
            return false;
        }
        *rw = w;
        *rx = x;
        return true;
    }

    void release_impl(void*, void* rw, void* rx, std::size_t bytes) {
        if (rw != nullptr)
            munmap(rw, bytes);
        if (rx != nullptr)
            munmap(rx, bytes);
    }

    void flush_impl(void*, void* rx, std::size_t len) {
        if (rx == nullptr || len == 0)
            return;
        static const std::size_t page_size = [] {
            const long v = sysconf(_SC_PAGESIZE);
            return v > 0 ? static_cast<std::size_t>(v) : std::size_t{4096};
        }();
        __builtin___clear_cache(static_cast<char*>(rx), static_cast<char*>(rx) + len);
        // QEMU TCG（用户态 syscall 258 ENOSYS）无法感知 memfd 另一个 RW 别名对 RX 页的改写，
        // 而增量 append 会在旧 exit_stub 地址覆写新指令；对 RX 页做一次
        // PROT_READ → PROT_READ|PROT_EXEC 往返可强制 TCG 作废该页旧 TB（真机上亦安全，始终保持 W^X）。
        const auto addr  = reinterpret_cast<std::uintptr_t>(rx);
        const auto first = addr & ~(static_cast<std::uintptr_t>(page_size) - 1);
        const auto end   = (addr + len + page_size - 1) & ~(static_cast<std::uintptr_t>(page_size) - 1);
        const auto span  = static_cast<std::size_t>(end - first);
        void* const base = reinterpret_cast<void*>(first);
        if (mprotect(base, span, PROT_READ) == 0)
            mprotect(base, span, PROT_READ | PROT_EXEC);
    }

} // namespace

    code_memory_ops make_host_code_memory() {
        code_memory_ops m{};
        m.self      = nullptr;
        m.reserve   = &reserve_impl;
        m.release   = &release_impl;
        m.flush     = &flush_impl;
        // 稀疏 memfd：每段预留 4 GiB 虚拟地址，仅触达的宿主页实际占物理内存。
        // 分配器在段满时自动追加新段，大小类仍无上限；单段不宜过大——qemu-riscv64
        // 用户态实测 32 GiB 单段 mmap 会 ENOMEM（16 GiB 及以下可映射）。
        m.arena_reserve_bytes = std::size_t{4} << 30;
        return m;
    }

} // namespace cvm2::jit
