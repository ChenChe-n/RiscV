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

#include "cvm/vram/mmu.hpp"

namespace cvm::detail::vram {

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
            }
            live_ = 0;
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
        }

        /// 地址按 4 字节记，低两位不是地址的一部分
        void set_addr(unsigned i, std::uint64_t v) noexcept {
            if (locked(i))
                return;
            addr_[i] = v;
        }

        /// 当前有没有条目真的参与判定
        bool active() const noexcept {
            return live_ != 0;
        }

        /// pa 处的这一类访问在 p 级是否允许
        bool check(std::uint64_t pa, pmp_access acc, priv p) const noexcept {
            if (live_ == 0)
                return p == priv::machine;

            for (unsigned i = 0; i < pmp_entries; ++i) {
                const std::uint8_t c = cfg_[i];
                if ((c & a_mask) == a_off || !hit(i, pa))
                    continue;
                // 命中即定论：机器模式只被锁定条目约束
                if (p == priv::machine && (c & l) == 0)
                    return true;
                return (c & need(acc)) != 0;
            }
            return p == priv::machine;
        }

    private:
        static constexpr std::uint8_t need(pmp_access acc) noexcept {
            return acc == pmp_access::read  ? r
                   : acc == pmp_access::write ? w
                                              : x;
        }

        /// 第 i 条是否覆盖 pa。区分 TOR / NA4 / NAPOT 三种编码
        bool hit(unsigned i, std::uint64_t pa) const noexcept {
            const std::uint64_t a = addr_[i];
            switch (cfg_[i] & a_mask) {
            case a_tor: {
                const std::uint64_t lo = i == 0 ? 0 : addr_[i - 1] << 2;
                const std::uint64_t hi = a << 2;
                return pa >= lo && pa < hi;
            }
            case a_na4: return within(pa, a << 2, 4);
            case a_napot: {
                // 尾部连续 1 的个数决定区间大小：n 个 1 就是 2^(n+3) 字节。
                // 全 1 的地址给出整段物理空间，此处先截住，免得移位超过字宽
                const unsigned n = static_cast<unsigned>(std::countr_zero(~a));
                if (n >= 61)
                    return true;
                const std::uint64_t mask = (std::uint64_t{1} << n) - 1;
                return within(pa, (a & ~mask) << 2, std::uint64_t{1} << (n + 3));
            }
            default: return false;
            }
        }

        /// 区间判定写成减法，越靠前的地址回绕成极大的数而不被判进区间
        static constexpr bool within(std::uint64_t pa, std::uint64_t base, std::uint64_t size) noexcept {
            return pa >= base && pa - base < size;
        }

        std::uint8_t  cfg_[pmp_entries]{};
        std::uint64_t addr_[pmp_entries]{};
        /// 非 OFF 的条目数：为零时走「机器模式全通」的捷径
        unsigned live_ = 0;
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

        void set_priv(priv code, priv data) noexcept {
            code_ = code;
            data_ = data;
        }

        /// 取指按取指一侧的级判，数据访问按数据一侧的级判
        bool allows(std::uint64_t pa, pmp_access acc, bool as_code) const noexcept {
            return file_.check(pa, acc, as_code ? code_ : data_);
        }

    private:
        pmp_file file_{};
        priv     code_ = priv::machine;
        priv     data_ = priv::machine;
    };

} // namespace cvm::detail::vram
