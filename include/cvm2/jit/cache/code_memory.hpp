#pragma once

/// JIT 代码内存的平台接口：一次预留大段虚拟地址并得到 RW/RX 两个别名视图，
/// 由平台后端实现惰性提交与指令缓存刷新；主库只依赖这份函数表，不包含 OS 头。
#include <cstddef>
#include <cstdint>

namespace cvm2::jit {

    struct code_memory_ops {
        void* self = nullptr;
        bool (*reserve)(void* self, std::size_t bytes, void** rw, void** rx) = nullptr;
        void (*release)(void* self, void* rw, void* rx, std::size_t bytes) = nullptr;
        void (*flush)(void* self, void* rx, std::size_t len) = nullptr;
        std::size_t arena_reserve_bytes = 0;

        bool attached() const noexcept {
            return reserve != nullptr && release != nullptr && flush != nullptr &&
                   arena_reserve_bytes != 0;
        }
    };

    /// 由宿主平台绑定实现（examples/linux-console/jit/jit_mem_win.cpp 或 jit_mem_posix.cpp）
    code_memory_ops make_host_code_memory();

} // namespace cvm2::jit
