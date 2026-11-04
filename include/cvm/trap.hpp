#pragma once

#include <cstdint>
#include <stdexcept>

namespace cvm {

    /// 客户机陷入；宿主捕获后决定停机还是继续
    class trap : public std::runtime_error {
    public:
        explicit trap(const char* what)
            : std::runtime_error(what) {}
    };

    /// 未注册编码：既可能是非法指令，也可能是所需扩展未启用
    class illegal_instruction : public trap {
    public:
        illegal_instruction(std::uint32_t inst, std::uint64_t pc)
            : trap("illegal instruction"), inst_(inst), pc_(pc) {}

        std::uint32_t inst() const noexcept {
            return inst_;
        }
        std::uint64_t pc() const noexcept {
            return pc_;
        }

    private:
        std::uint32_t inst_;
        std::uint64_t pc_;
    };

    /// 取指地址未满足对齐：未启用 C 时须 4 字节对齐，启用时须 2 字节对齐
    class misaligned_fetch : public trap {
    public:
        explicit misaligned_fetch(std::uint64_t pc)
            : trap("misaligned fetch"), pc_(pc) {}

        std::uint64_t pc() const noexcept {
            return pc_;
        }

    private:
        std::uint64_t pc_;
    };

    /// 访存越界
    class memory_fault : public trap {
    public:
        memory_fault(std::uint64_t addr, std::uint64_t len, bool store)
            : trap(store ? "store fault" : "load fault"), addr_(addr), len_(len), store_(store) {}

        std::uint64_t addr() const noexcept {
            return addr_;
        }
        std::uint64_t len() const noexcept {
            return len_;
        }
        bool store() const noexcept {
            return store_;
        }

    private:
        std::uint64_t addr_;
        std::uint64_t len_;
        bool          store_;
    };

} // namespace cvm
