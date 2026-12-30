#pragma once

/// 物理内存保护：16 条条目，编码与 pmpcfg / pmpaddr 一致。
/// 判定在物理地址上做，与分页无关——分页把虚拟地址翻成物理地址之后，
/// 页表遍历本身的每一次读也要过这一关。
///
/// 条目顺序即优先级：编号小的先命中，命中即定论，不再看后面的条目。
/// 机器模式只受锁定条目约束，其余情况命中即按 R / W / X 判；
/// 一条都不命中时机器模式放行、监督与用户模式一律拦下——因此启用 S / U
/// 之后软件必须先用 pmpaddr0 / pmpcfg0 把物理地址空间放出来。

#include <bit>
#include <cstdint>

#include "cvm2/memory/context.hpp"

namespace cvm2::detail::memory {

    /// 条目数固定 16，正好是 64 位上 pmpcfg0–pmpcfg1 覆盖的条数
    inline constexpr unsigned pmp_entries = 16;

    enum class pmp_access : std::uint8_t {
        read,
        write,
        execute,
    };

    class pmp_file {
    public:        // cfg 字节的位布局；A 字段是两位，四种取值见下
        static constexpr std::uint8_t r       = 1u << 0;
        static constexpr std::uint8_t w       = 1u << 1;
        static constexpr std::uint8_t x       = 1u << 2;
        static constexpr std::uint8_t a_mask  = 3u << 3;
        static constexpr std::uint8_t a_off   = 0u << 3;
        static constexpr std::uint8_t a_tor   = 1u << 3;
        static constexpr std::uint8_t a_na4   = 2u << 3;
        static constexpr std::uint8_t a_napot = 3u << 3;
        static constexpr std::uint8_t l       = 1u << 7;

        /// 复位状态：全零，等于谁都拦——机器模式照常通行
        void clear() noexcept {
            for (unsigned i = 0; i < pmp_entries; ++i) {
                cfg_[i]  = 0;
                addr_[i] = 0;
                base_[i] = 0;
                size_[i] = 0;
            }
            live_ = 0;
            ++gen_;
        }

        /// 判定的代数：任何一次会让结论变化的写入都把它加一。
        ///
        /// 访存侧按页缓存判定结果，靠这个数与缓存里的戳比对来失效——
        /// 没有它，软件改一条 pmpcfg 之后旧结论会一直生效
        std::uint64_t generation() const noexcept {
            return gen_;
        }

        std::uint8_t cfg(unsigned i) const noexcept {
            return cfg_[i];
        }

        std::uint64_t addr(unsigned i) const noexcept {
            return addr_[i];
        }

        /// 锁定之后该条目的配置与地址都不再接受写入，这是软件给自己上锁的唯一手段
        bool locked(unsigned i) const noexcept {
            return (cfg_[i] & l) != 0;
        }

        /// 只保留配置字段里有效的位；A 之外的保留位读作 0
        void set_cfg(unsigned i, std::uint8_t v) noexcept {
            if (locked(i))
                return;
            const std::uint8_t next = static_cast<std::uint8_t>(v & (r | w | x | a_mask | l));
            if ((cfg_[i] & a_mask) == a_off && (next & a_mask) != a_off)
                ++live_;
            else if ((cfg_[i] & a_mask) != a_off && (next & a_mask) == a_off)
                --live_;
            cfg_[i] = next;
            decode(i);
            ++gen_;
        }

        /// 地址按 4 字节记，低两位不是地址的一部分。
        /// TOR 条目的下界取自前一条的地址，所以本条改地址时相邻下一条也要重解
        void set_addr(unsigned i, std::uint64_t v) noexcept {
            if (locked(i))
                return;
            addr_[i] = v;
            decode(i);
            if (i + 1 < pmp_entries)
                decode(i + 1);
            ++gen_;
        }

        /// 当前有没有条目真的参与判定
        bool active() const noexcept {
            return live_ != 0;
        }

        /// pa 处的这一类访问在 p 级是否允许
        bool check(std::uint64_t pa, pmp_access acc, mode p) const noexcept {
            return check_bits(pa, need(acc), p);
        }

        /// Every byte in [pa, pa + len) must allow this permission. A range
        /// wholly decided by its first overlapping entry needs only one scan
        /// over the fixed PMP table; partial/priority-overlap cases keep the
        /// byte-exact behavior through the original point check.
        bool check_range(std::uint64_t pa, std::uint64_t len,
                         pmp_access acc, mode p) const noexcept {
            return check_range_bits(pa, len, need(acc), p);
        }

        /// CMO management accepts either read or write permission per byte.
        bool check_read_or_write_range(std::uint64_t pa, std::uint64_t len,
                                       mode p) const noexcept {
            return check_range_bits(pa, len, r | w, p);
        }

    private:
        bool check_bits(std::uint64_t pa, std::uint8_t required, mode p) const noexcept {
            if (live_ == 0)
                return p == mode_m;

            for (unsigned i = 0; i < pmp_entries; ++i) {
                // OFF 条目解码成空区间，与未命中同一处理
                if (pa - base_[i] >= size_[i])
                    continue;
                const std::uint8_t c = cfg_[i];
                // 命中即定论：机器模式只被锁定条目约束
                if (p == mode_m && (c & l) == 0)
                    return true;
                return (c & required) != 0;
            }
            return p == mode_m;
        }

        bool check_range_bits(std::uint64_t pa, std::uint64_t len,
                              std::uint8_t required, mode p) const noexcept {
            if (len == 0)
                return true;
            if (len > ~std::uint64_t{0} - pa)
                return false;
            if (live_ == 0)
                return p == mode_m;

            for (unsigned i = 0; i < pmp_entries; ++i) {
                const std::uint64_t size = size_[i];
                if (size == 0)
                    continue;
                const std::uint64_t base = base_[i];
                const bool starts_inside = pa >= base && pa - base < size;
                const bool entry_starts_inside = pa < base && base - pa < len;
                if (!starts_inside && !entry_starts_inside)
                    continue;

                // Since this is the first entry overlapping the request, it
                // decides every byte when it contains the whole range.
                if (starts_inside && len <= size - (pa - base)) {
                    const std::uint8_t c = cfg_[i];
                    return p == mode_m && (c & l) == 0 ? true : (c & required) != 0;
                }

                // A partial first overlap can leave bytes for later entries
                // (or the M-mode default), so preserve exact priority semantics.
                for (std::uint64_t offset = 0; offset < len; ++offset)
                    if (!check_bits(pa + offset, required, p))
                        return false;
                return true;
            }
            return p == mode_m;
        }

        static constexpr std::uint8_t need(pmp_access acc) noexcept {
            return acc == pmp_access::read  ? r
                   : acc == pmp_access::write ? w
                                              : x;
        }

        /// 把第 i 条的 cfg / addr 解码成「基址 + 大小」。
        /// 解码做在写入侧：CSR 写是罕见事件，而区间判定在每次访存上都跑。
        /// OFF 条目解码成零大小；NAPOT 全 1 地址给出整段物理空间。
        /// 判定用减法比较（pa - base < size），越靠前的地址回绕成极大的数
        /// 而不被判进区间，与逐次解码的旧判定逐位一致
        void decode(unsigned i) noexcept {
            const std::uint64_t a = addr_[i];
            switch (cfg_[i] & a_mask) {
            case a_tor: {
                // 上界不高于下界的畸形 TOR 是空区间，不能让减法回绕成巨数
                const std::uint64_t hi = a << 2;
                base_[i] = i == 0 ? 0 : addr_[i - 1] << 2;
                size_[i] = hi > base_[i] ? hi - base_[i] : 0;
                break;
            }
            case a_na4:
                base_[i] = a << 2;
                size_[i] = 4;
                break;
            case a_napot: {
                // 尾部连续 1 的个数决定区间大小：n 个 1 就是 2^(n+3) 字节
                const unsigned n = static_cast<unsigned>(std::countr_zero(~a));
                if (n >= 61) {
                    base_[i] = 0;
                    size_[i] = ~std::uint64_t{0};
                    break;
                }
                const std::uint64_t mask = (std::uint64_t{1} << n) - 1;
                base_[i] = (a & ~mask) << 2;
                size_[i] = std::uint64_t{1} << (n + 3);
                break;
            }
            default:
                base_[i] = 0;
                size_[i] = 0;
                break;
            }
        }

        std::uint8_t  cfg_[pmp_entries]{};
        std::uint64_t addr_[pmp_entries]{};
        /// 写入时解码出的区间 [base, base + size)；判定路径只碰这两个数组
        std::uint64_t base_[pmp_entries]{};
        std::uint64_t size_[pmp_entries]{};
        /// 非 OFF 的条目数：为零时走「机器模式全通」的捷径
        unsigned live_ = 0;
        /// 判定代数：写入口每改一次就加一，供访存侧的判定缓存失效
        std::uint64_t gen_ = 1;
    };

    /// 未启用监督 / 用户模式时的保护策略：零状态，判定整段在编译期消失。
    /// 此时机器恒在机器模式，没有谁需要被保护——条目的语义也就无从谈起
    struct no_protect {
        static constexpr bool present = false;
    };

    /// 内存侧有没有装配保护条目
    template <class M>
    concept has_pmp = requires(M& m) { m.pmp(); };

    /// 保护状态：条目 + 当前的两级有效特权级。两者必须同源更新，
    /// 因此合成一个对象，不给「条目看了旧的级」留缝隙
    class protect {
    public:
        static constexpr bool present = true;

        pmp_file& file() noexcept {
            return file_;
        }
        const pmp_file& file() const noexcept {
            return file_;
        }

        void set_priv(mode code, mode data) noexcept {
            code_ = code;
            data_ = data;
        }

        /// 取指按取指一侧的级判，数据访问按数据一侧的级判
        bool allows(std::uint64_t pa, pmp_access acc, bool as_code) const noexcept {
            return file_.check(pa, acc, as_code ? code_ : data_);
        }

        bool allows_range(std::uint64_t pa, std::uint64_t len,
                          pmp_access acc, bool as_code) const noexcept {
            return file_.check_range(pa, len, acc, as_code ? code_ : data_);
        }

        bool allows_read_or_write_range(std::uint64_t pa, std::uint64_t len,
                                        bool as_code) const noexcept {
            return file_.check_read_or_write_range(pa, len, as_code ? code_ : data_);
        }

    private:
        pmp_file file_{};
        mode     code_ = mode_m;
        mode     data_ = mode_m;
    };

} // namespace cvm2::detail::memory
