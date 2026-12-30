// Windows 平台的 JIT 代码内存绑定：页面文件支持的节 + RW/RX 两个 MapViewOfFile 别名。
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>

#include "cvm2/jit/cache/code_memory.hpp"

namespace cvm2::jit {
namespace {

    bool reserve_impl(void*, std::size_t bytes, void** rw, void** rx) {
        if (bytes == 0 || bytes > (std::size_t{1} << 40))
            return false;
        const std::uint64_t n = bytes;
        // PAGE_EXECUTE_READWRITE 节允许同一物理页同时建 RW 与 RX 视图
        HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE,
                                      static_cast<DWORD>(n >> 32), static_cast<DWORD>(n), nullptr);
        if (h == nullptr)
            return false;
        void* w = MapViewOfFile(h, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, bytes);
        void* x = w ? MapViewOfFile(h, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, bytes) : nullptr;
        CloseHandle(h); // 视图在 UnmapViewOfFile 前保持有效
        if (w == nullptr || x == nullptr) {
            if (w != nullptr)
                UnmapViewOfFile(w);
            if (x != nullptr)
                UnmapViewOfFile(x);
            return false;
        }
        *rw = w;
        *rx = x;
        return true;
    }

    void release_impl(void*, void* rw, void* rx, std::size_t) {
        if (rw != nullptr)
            UnmapViewOfFile(rw);
        if (rx != nullptr)
            UnmapViewOfFile(rx);
    }

    void flush_impl(void*, void* rx, std::size_t len) {
        if (rx != nullptr && len != 0)
            FlushInstructionCache(GetCurrentProcess(), rx, len);
    }

} // namespace

    code_memory_ops make_host_code_memory() {
        code_memory_ops m{};
        m.self      = nullptr;
        m.reserve   = &reserve_impl;
        m.release   = &release_impl;
        m.flush     = &flush_impl;
        // Windows 的页文件提交上限小于 1 TiB；每类按 1 GiB 段惰性追加，
        // 满后由分配器追加新段，逻辑上仍无大小类上限。
        m.arena_reserve_bytes = std::size_t{1} << 30;
        return m;
    }

} // namespace cvm2::jit
