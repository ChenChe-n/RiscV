#pragma once

/// 地址翻译的运行期上下文。分页的有无是编译期的事，这里只回答
/// 「现在要不要翻译、按哪个特权级、看哪个根页表」。
/// 由控制状态寄存器的写入路径与特权级切换同步进来，内存子系统因此
/// 不需要认识那些寄存器。

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "cvm/mode.hpp"

namespace cvm::detail::vram {

    /// 页大小是存储与翻译共用的地基，真值只在这里
    inline constexpr std::uint64_t page_bits = 12;
    inline constexpr std::uint64_t page_size = 1ull << page_bits;

    /// 保护放行摘要按「访问类型 × 特权级编码」索引：访问三种，级的编码占四个槽。
    /// 编码值直接作下标，不另造一层映射
    inline constexpr unsigned grant_slots = 3 * 4;
    using grant_map                      = std::array<std::uint8_t, grant_slots>;

    /// 一个物理页的保护判定摘要。版本为零表示不可用，命中路径须退回逐地址判定；
    /// 保护配置的版本从一开始，零因此是安全的哨兵
    struct grant_summary {
        std::uint64_t rev = 0;
        grant_map     map{};
    };

    /// 翻译缓存：命中就不再走页表。
    ///
    /// 失效靠全局版本号递增，不清数组——凡是会让旧翻译失效的动作
    /// （换根页表、栅栏指令、宿主改写内存）都只把版本号加一，
    /// 旧条目因版本不匹配而自然出局，缓存容量因此与失效频率无关。
    ///
    /// 条目除「版本、虚拟页号、页指针」外还带物理页基址与页表项标志，
    /// 因为命中路径绕过了页表遍历，而这两样不能跟着被绕过：
    /// 保护判定做在物理地址上，权限复查（含访问位、脏位与用户页规则）
    /// 依赖当前特权级，翻译时它们还没定。只读页的拦截也记在标志里。
    ///
    /// 保护判定自己也按物理页预先算成摘要随条目存下：命中时按当下的访问类型
    /// 与有效特权级取值即可，不必每次重扫保护条目。摘要带配置版本，配置一改
    /// 就不再同源；页内判定不恒定的条目则干脆不带摘要，退回逐地址判定。
    ///
    /// 组相联两路，散列定组；组内顺序探测，都未命中时写入第一路。
    /// 所有叶子一律按 4K 粒度缓存，超级页也不例外：大页基址与虚拟地址低位
    /// 拼出的物理页号是确定的，条目存的只是单个 4K 页的指针，
    /// 不要求整个大页在宿主页池里连续。
    class translation_cache {
    public:
        /// 旧翻译全部作废。栅栏指令、换根页表、宿主改写内存都走这里
        void bump_version() noexcept {
            ++version_;
        }

    protected:
        translation_cache() : entries_(kSets * kWays) {}

        /// 最低位是只读页的拦截标记，不属于页表项本身
        static constexpr std::uint32_t kRoFlag = 1u << 10;

        struct entry {
            std::uint64_t  version = 0;                     ///< 填入时的全局版本
            std::uint64_t  page_va = 0;                     ///< 虚拟页基址，作标签
            std::uint64_t  pa      = 0;                     ///< 物理页基址，保护判定按它查
            std::byte*     page    = nullptr;               ///< 宿主页指针；未映射页为空，走慢路径
            std::uint32_t  pte     = 0;                     ///< 页表项低十位，外加只读标记
            grant_summary  pmp{};                           ///< 该物理页的保护放行摘要
        };

        /// 组内两路顺序探测，命中返回条目，未命中返回空
        const entry* lookup(std::uint64_t va) const noexcept {
            const std::uint64_t vpn = va >> page_bits;
            const std::uint64_t h   = (vpn ^ (vpn >> 13)) & (kSets - 1);
            const entry*        set = entries_.data() + h * kWays;
            if (set[0].version == version_ && set[0].page_va == vpn)
                return &set[0];
            if (set[1].version == version_ && set[1].page_va == vpn)
                return &set[1];
            return nullptr;
        }

        /// 写入第一路。页指针、只读标记与保护摘要都由调用方按物理页算出——
        /// 缓存这一层不认识存储层的页组织，也不认识保护条目的编码
        void fill(std::uint64_t va, std::uint64_t page_pa, std::byte* page, bool readonly,
                  std::uint32_t pte, const grant_summary& pmp) const noexcept {
            const std::uint64_t vpn = va >> page_bits;
            const std::uint64_t h   = (vpn ^ (vpn >> 13)) & (kSets - 1);
            entry&              e   = entries_[h * kWays];
            e.version               = version_;
            e.page_va               = vpn;
            e.pa                    = page_pa;
            e.page                  = page;
            e.pte                   = pte | (readonly ? kRoFlag : 0u);
            e.pmp                   = pmp;
        }

        static constexpr unsigned kSets = 4096;
        static constexpr unsigned kWays = 2;

        mutable std::vector<entry> entries_;
        mutable std::uint64_t      version_ = 1;
    };

    struct mmu_ctx {
        std::uint64_t     satp  = 0;      ///< 根页表基址与模式
        mode              level = mode_m; ///< 当前特权级：取指、控制状态寄存器权限、陷入判定
        /// 数据访存的分叉：只有机器模式置起降权位时才有值，常态与当前级同源，
        /// 因此这里不存第二份副本，空就表示「跟随当前级」
        std::optional<mode> data{};
        bool sum = false; ///< 监督模式允许读写用户页
        bool mxr = false; ///< 可执行页也算可读

        /// 取指与数据共用同一个当前级，只有降权时才分叉。两者都只由这一个入口同步
        void set_level(mode current, mode accessor) noexcept {
            level = current;
            data  = accessor == current ? std::nullopt : std::optional<mode>{accessor};
        }

        mode current() const noexcept {
            return level;
        }

        /// 数据访存按这一级查权限，与 current() 的区别只在降权
        mode accessor() const noexcept {
            return data.value_or(level);
        }
    };

    /// 一次访存是否跨页。跨页时两页的映射与权限可能不同，必须分别翻译
    constexpr bool page_cross(std::uint64_t va, std::uint64_t len) noexcept {
        return (va & 0xFFF) + len > 0x1000;
    }

} // namespace cvm::detail::vram
