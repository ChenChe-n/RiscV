#pragma once

/// 地址翻译的运行期上下文。分页的有无是编译期的事，这里只回答
/// 「现在要不要翻译、按哪个特权级、看哪个根页表」。
/// 由控制状态寄存器的写入路径与特权级切换同步进来，内存子系统因此
/// 不需要认识那些寄存器。

#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <vector>

#include "cvm/mode.hpp"
#include "cvm/port.hpp"

namespace cvm::detail::vram {

    /// 页大小是存储与翻译共用的地基，真值只在这里
    inline constexpr std::uint64_t page_bits = 12;
    inline constexpr std::uint64_t page_size = 1ull << page_bits;

    /// 保护放行摘要按「访问类型 × 特权级编码」索引：访问三种，级的编码占四个槽，
    /// 共十二个结论。每个结论只有放行 / 拦下两种取值，因此整个摘要就是一个位掩码。
    /// 编码值直接作位号，不另造一层映射
    inline constexpr unsigned grant_slots = 3 * 4;
    using grant_mask                     = std::uint16_t;
    /// 紧接结果位的一位：摘要可用。零就是不可用，命中路径须退回逐地址判定
    inline constexpr grant_mask grant_valid = grant_mask{1} << grant_slots;
    static_assert(grant_slots + 1 <= sizeof(grant_mask) * 8);

    /// 翻译缓存：命中就不再走页表。
    ///
    /// 失效靠全局版本号递增，不清数组——凡是会让旧翻译失效的动作
    /// （换根页表、栅栏指令、宿主改写内存、保护配置改写）都只把版本号加一，
    /// 旧条目因版本不匹配而自然出局，缓存容量因此与失效频率无关。
    ///
    /// 条目除「版本、虚拟页号、页指针」外还带物理页基址与页表项标志，
    /// 因为命中路径绕过了页表遍历，而这两样不能跟着被绕过：
    /// 保护判定做在物理地址上，权限复查（含访问位、脏位与用户页规则）
    /// 依赖当前特权级，翻译时它们还没定。只读页的拦截也记在标志里。
    ///
    /// 保护判定自己也按物理页预先算成位掩码随条目存下：命中时按当下的访问类型
    /// 与有效特权级取一位即可，不必每次重扫保护条目。配置版本存在缓存这一层，
    /// 配置一改就加一次全局版本号，整张旧翻译连同掩码一起出局——版本不必每个
    /// 条目再存一份。页内判定不恒定的条目干脆不带掩码，退回逐地址判定。
    ///
    /// 组相联两路，散列定组；组内顺序探测，都未命中时写入第一路。
    /// 所有叶子一律按 4K 粒度缓存，超级页也不例外：大页基址与虚拟地址低位
    /// 拼出的物理页号是确定的，条目存的只是单个 4K 页的指针，
    /// 不要求整个大页在宿主页池里连续。
    /// Guarded 决定有没有保护配置版本要同步：未装配保护时这一整关连状态
    /// 一起被裁掉，命中路径不该为不存在的可选能力付一次比较
    template <bool Guarded>
    class translation_cache {
        static constexpr bool guarded = Guarded;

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
            std::uint64_t version = 0;       ///< 填入时的全局版本
            std::uint64_t page_va = 0;       ///< 虚拟页基址，作标签
            std::uint64_t pa      = 0;       ///< 物理页基址，保护判定按它查
            std::byte*    page    = nullptr; ///< 宿主页指针；未映射页为空，走慢路径
            std::uint32_t pte     = 0;       ///< 页表项低十位，外加只读标记
            grant_mask    grant   = 0;       ///< 该物理页的保护放行掩码，零表示不可用
        };

        /// 条目大小直接决定这张表的宿主缓存占用，命中路径每次都要摸它。
        /// 摘要必须留在原有尾部空隙里；再加字段等于把整张表推大一圈，
        /// 换来的那点判定省时会先被访存代价吃掉
        static_assert(sizeof(entry) <= 40);

        /// 保护配置换了版，旧翻译连同掩码一起出局。失效仍只走加版本号这一条路，
        /// 因此不需要逐条目比对配置版本；查找与填入都要过这一关，免得只走翻译
        /// 的路径把新掩码填进旧版本下、旧条目却还留着
        void sync_grant(std::uint64_t pmp_rev) const noexcept {
            if constexpr (guarded) {
                if (grant_rev_ == pmp_rev) [[likely]]
                    return;
                ++version_;
                grant_rev_ = pmp_rev;
            }
        }

        /// 组内两路顺序探测，命中返回条目，未命中返回空
        const entry* lookup(std::uint64_t va, std::uint64_t pmp_rev) const noexcept {
            sync_grant(pmp_rev);
            const std::uint64_t vpn = va >> page_bits;
            const std::uint64_t h   = (vpn ^ (vpn >> 13)) & (kSets - 1);
            const entry*        set = entries_.data() + h * kWays;
            if (set[0].version == version_ && set[0].page_va == vpn)
                return &set[0];
            if (set[1].version == version_ && set[1].page_va == vpn)
                return &set[1];
            return nullptr;
        }

        /// 写入第一路。页指针、只读标记与保护掩码都由调用方按物理页算出——
        /// 缓存这一层不认识存储层的页组织，也不认识保护条目的编码
        void fill(std::uint64_t va, std::uint64_t page_pa, std::byte* page, bool readonly,
                  std::uint32_t pte, grant_mask grant, std::uint64_t pmp_rev) const noexcept {
            sync_grant(pmp_rev);
            const std::uint64_t vpn = va >> page_bits;
            const std::uint64_t h   = (vpn ^ (vpn >> 13)) & (kSets - 1);
            entry&              e   = entries_[h * kWays];
            e.version               = version_;
            e.page_va               = vpn;
            e.pa                    = page_pa;
            e.page                  = page;
            e.pte                   = pte | (readonly ? kRoFlag : 0u);
            e.grant                 = grant;
        }

        static constexpr unsigned kSets = 4096;
        static constexpr unsigned kWays = 2;

        /// 未装配保护时没有配置版本要记，这个状态也一起消失
        struct no_grant_rev {};
        using grant_rev_t = std::conditional_t<guarded, std::uint64_t, no_grant_rev>;
        static_assert(guarded == !std::is_empty_v<grant_rev_t>);

        mutable std::vector<entry> entries_;
        mutable std::uint64_t      version_ = 1;
        CVM_NO_UNIQUE_ADDRESS mutable grant_rev_t grant_rev_{};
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
