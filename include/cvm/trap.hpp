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

    /// ECALL / EBREAK：主动陷入，交由宿主处理。
    /// 精确异常语义：pc 停在陷入指令本身，库不推进 pc，恢复点由宿主决定
    class environment_call : public trap {
    public:
        enum class type : std::uint8_t { ecall, ebreak };

        environment_call(type t, std::uint32_t inst, std::uint8_t len, std::uint64_t pc)
            : trap(t == type::ebreak ? "breakpoint" : "environment call"),
              type_(t), len_(len), inst_(inst), pc_(pc) {}

        type kind() const noexcept {
            return type_;
        }
        std::uint32_t inst() const noexcept {
            return inst_;
        }
        std::uint8_t length() const noexcept {
            return len_;
        }
        std::uint64_t pc() const noexcept {
            return pc_;
        }

        /// 宿主选择「跳过陷入指令」时的恢复点；只给值，不写回寄存器
        std::uint64_t resume_pc() const noexcept {
            return pc_ + len_;
        }

    private:
        type          type_;
        std::uint8_t  len_;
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

    /// 数据访存地址未自然对齐。普通 load/store 走 memcpy，本实现不做对齐检查；
    /// LR / SC / AMO 的原子性以自然对齐为前提（保留集也要覆盖寻址字的全部字节），
    /// 故只有这三类指令拦下
    class misaligned_access : public trap {
    public:
        misaligned_access(std::uint64_t addr, std::uint64_t len, bool store)
            : trap(store ? "misaligned store" : "misaligned load"),
              addr_(addr), len_(len), store_(store) {}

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

    /// 地址翻译失败：页表项无效、权限不足，或 Svade 下 A/D 位未置。
    /// cause 沿用特权规范编号，宿主可直接写进 mcause / scause
    class page_fault : public trap {
    public:
        enum class access : std::uint32_t {
            instruction = 12,
            load        = 13,
            store       = 15,
        };

        page_fault(std::uint64_t vaddr, access a)
            : trap(a == access::instruction ? "instruction page fault"
                                            : (a == access::load ? "load page fault"
                                                                 : "store page fault"))
            , vaddr_(vaddr)
            , access_(a) {}

        std::uint64_t vaddr() const noexcept {
            return vaddr_;
        }
        access kind() const noexcept {
            return access_;
        }
        std::uint32_t cause() const noexcept {
            return static_cast<std::uint32_t>(access_);
        }

    private:
        std::uint64_t vaddr_;
        access        access_;
    };

} // namespace cvm
