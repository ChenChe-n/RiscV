#pragma once

/// 客户机陷入：以返回值传递，不用 C++ 异常。
/// 正常路径一律空指针，不分配内存；只有真的出错才构造一次对象。
///
/// 异常对象只存字段，不带格式化文本——原因由宿主或陷入层按编号与现场自行组织。
/// 也不存出错指令的地址：精确异常保证陷入时 pc 停在出错指令上，
/// 地址只有寄存器组一个来源，异常里再抄一份只会造出第二个真值。

#include <cstdint>
#include <memory>
#include <utility>
#include <variant>

namespace cvm2 {

    /// 未注册编码，或半合法编码里的非法取值；字段是指令编码本身
    struct illegal_instruction {
        std::uint32_t inst;
    };

    /// 主动陷入。长度用于算「跳过本条之后的地址」，它是唯一需要从 pc 派生的量
    struct environment_call {
        enum class type : std::uint8_t { ecall, ebreak };

        type          kind;
        std::uint32_t inst;
        std::uint8_t  len;
    };

    /// 指令地址未满足 IALIGN。普通取指失败时 addr 是 pc，控制转移失败时是目标地址。
    struct misaligned_fetch {
        std::uint64_t addr = 0;
    };

    /// 数据访存未自然对齐。只有原子类指令拦下——普通 load / store 按字节搬运，
    /// 不存在对齐要求
    struct misaligned_access {
        std::uint64_t addr;
        std::uint64_t len;
        bool          store;
    };

    /// 访存失败：地址落在物理存储之外，或物理内存保护不允许。
    /// 取值就是陷入原因号，陷入层据此直接写 mcause / scause
    struct memory_fault {
        enum class access : std::uint32_t {
            instruction = 1,
            load        = 5,
            store       = 7,
        };

        std::uint64_t addr;
        std::uint64_t len;
        access        kind;

        constexpr std::uint32_t cause() const noexcept {
            return static_cast<std::uint32_t>(kind);
        }
    };

    /// 地址翻译失败：页表项无效、权限不足，或 Svade 下 A / D 位未置
    struct page_fault {
        enum class access : std::uint32_t {
            instruction = 12,
            load        = 13,
            store       = 15,
        };

        std::uint64_t vaddr;
        access        kind;

        constexpr std::uint32_t cause() const noexcept {
            return static_cast<std::uint32_t>(kind);
        }
    };

    using trap     = std::variant<illegal_instruction,
                                  environment_call,
                                  misaligned_fetch,
                                  misaligned_access,
                                  memory_fault,
                                  page_fault>;
    using trap_ptr = std::unique_ptr<trap>;

    /// 构造一次陷入。只在异常路径调用
    template <class T>
    trap_ptr make_trap(T value) {
        return std::make_unique<trap>(std::move(value));
    }

    /// 一次读的结果：值与失败原因互斥。正常路径没有分配，只多一个空指针
    template <class T>
    struct load_result {
        T        value{};
        trap_ptr err;

        explicit operator bool() const noexcept {
            return static_cast<bool>(err);
        }
    };

    /// 一次地址翻译的结果
    struct phys_result {
        std::uint64_t pa = 0;
        trap_ptr      err;

        explicit operator bool() const noexcept {
            return static_cast<bool>(err);
        }
    };

    /// 翻译成功的物理地址
    inline phys_result ok_phys(std::uint64_t pa) noexcept {
        return {pa, {}};
    }

} // namespace cvm2
