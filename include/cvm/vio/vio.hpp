#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>

namespace cvm {

    /// 客户机物理内存：一整块连续映射，访存就是一次 memcpy
    /// 只负责边界检查，越界如何处置由调用方决定（客户机异常 / 宿主断言）
    class vio {
    public:
    private:
    };

} // namespace cvm
