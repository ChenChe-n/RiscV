// POSIX/Linux 平台的 JIT 代码内存绑定：memfd 大稀疏文件 + 两次 mmap 共享映射。
#ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>

#include "cvm2/jit/code_memory.hpp"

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
        if (rx != nullptr && len != 0)
            __builtin___clear_cache(static_cast<char*>(rx), static_cast<char*>(rx) + len);
    }

} // namespace

    code_memory_ops make_host_code_memory() {
        code_memory_ops m{};
        m.self      = nullptr;
        m.reserve   = &reserve_impl;
        m.release   = &release_impl;
        m.flush     = &flush_impl;
        // 稀疏 memfd：预留 1 TiB 虚拟地址，仅触达的宿主页实际占物理内存
        m.arena_reserve_bytes = std::size_t{1} << 40;
        return m;
    }

} // namespace cvm2::jit
