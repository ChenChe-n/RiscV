#pragma once

/// 设备树生成：从扩展清单与窗口布局导出扁平设备树（DTB）。
/// 这是「设备树是布局的序列化视图而不是输入」的兑现——清单里有什么，
/// 树里就写什么；清单裁掉一台设备，树里连节点都不出现。
/// 产物交给固件放进 a1，内核按自己的方式解析。Linux 的约定都在这里
/// 固化：DRAM 基址 0x8000_0000、riscv,svade（A/D 位软件管）、
/// stdout-path 指向串口。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <string>
#include <vector>

#include "cvm2/core/time.hpp"
#include "cvm2/devices/bus.hpp"
#include "cvm2/machine/machine.hpp"

namespace cvm2::dt {

    /// Linux 世界的 DRAM 基址：内核镜像、DTB、堆都从这里向上排
    inline constexpr std::uint64_t dram_base = 0x8000'0000ull;

    // ---- 大端写入：DTB 全程大端 ------------------------------------------------

    namespace detail {

        inline void be32(std::vector<std::byte> &out, std::uint32_t v) {
            out.push_back(static_cast<std::byte>(v >> 24));
            out.push_back(static_cast<std::byte>(v >> 16));
            out.push_back(static_cast<std::byte>(v >> 8));
            out.push_back(static_cast<std::byte>(v));
        }

        /// 结构块的 token
        inline constexpr std::uint32_t tok_begin = 1, tok_end = 2,
                                        tok_prop = 3, tok_nop = 4, tok_done = 9;

        inline void pad4(std::vector<std::byte> &out) {
            while (out.size() % 4 != 0)
                out.push_back(std::byte{});
        }

        /// 结构 + 字符串两块的装配器。字符串按「名字 + NUL」整串查重，
        /// 免得 reg 被当成 ranges 的尾巴
        class blob {
        public:
            void begin_node(const std::string &name) {
                be32(st_, tok_begin);
                append(st_, name);
                st_.push_back(std::byte{});
                pad4(st_);
            }

            void end_node() { be32(st_, tok_end); }

            void prop(const std::string &name, const void *data, std::size_t len) {
                be32(st_, tok_prop);
                be32(st_, static_cast<std::uint32_t>(len));
                be32(st_, string_off(name));
                const auto *p = static_cast<const std::byte *>(data);
                for (std::size_t i = 0; i < len; ++i)
                    st_.push_back(p[i]);
                pad4(st_);
            }

            void prop_str(const std::string &name, const std::string &value) {
                prop(name, value.data(), value.size() + 1);
            }

            /// Device-tree string list: each item has its own NUL terminator.
            void prop_strlist(const std::string &name,
                              const std::vector<std::string> &values) {
                std::vector<std::byte> raw;
                for (const auto &value : values) {
                    for (char c : value)
                        raw.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
                    raw.push_back(std::byte{});
                }
                prop(name, raw.data(), raw.size());
            }

            /// 零长属性：ranges 空表、interrupt-controller 这类纯存在性标记
            void prop_empty(const std::string &name) {
                prop(name, nullptr, 0);
            }

            void prop_u32(const std::string &name, std::uint32_t v) {
                prop_cells(name, {v});
            }

            /// 一串 32 位单元（大端原样写入），reg/interrupts 都是这个形状
            void prop_cells(const std::string &name,
                            std::initializer_list<std::uint32_t> cells) {
                std::vector<std::byte> raw;
                for (std::uint32_t c : cells)
                    be32(raw, c);
                prop(name, raw.data(), raw.size());
            }

            /// 一个 64 位地址/长度写成两个 cell（#address-cells=2 的形状）
            void prop_u64(const std::string &name, std::uint64_t v) {
                prop_cells(name, {static_cast<std::uint32_t>(v >> 32),
                                  static_cast<std::uint32_t>(v)});
            }

            /// 收口： reservation 空表 + 三块拼成完整 DTB
            std::vector<std::byte> finish() && {
                be32(st_, tok_done);
                while (str_.size() % 4 != 0)
                    str_.push_back('\0');
                std::vector<std::byte> out;
                const std::uint32_t total =
                    40 + 16 + static_cast<std::uint32_t>(st_.size()) +
                    static_cast<std::uint32_t>(str_.size());
                auto put = [&out](std::uint32_t v) { be32(out, v); };
                put(0xD00DFEED);          // 魔数，落盘即大端字节 d0 0d fe ed
                put(total);
                put(40 + 16);             // 结构块
                put(40 + 16 + static_cast<std::uint32_t>(st_.size())); // 字符串块
                put(40);                  // 保留内存表
                put(17);                  // 版本
                put(16);                  // 兼容下限
                put(0);                   // boot hart
                put(static_cast<std::uint32_t>(str_.size()));
                put(static_cast<std::uint32_t>(st_.size()));
                for (int i = 0; i < 16; ++i)
                    out.push_back(std::byte{}); // 空保留表：一条全零条目收尾
                out.insert(out.end(), st_.begin(), st_.end());
                out.insert(out.end(), reinterpret_cast<const std::byte *>(str_.data()),
                           reinterpret_cast<const std::byte *>(str_.data() + str_.size()));
                pad4(out); // 整块 4 字节对齐，宿主拷贝与内核解析都省心
                return out;
            }

        private:
            static void append(std::vector<std::byte> &out, const std::string &s) {
                for (char c : s)
                    out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
            }

            std::uint32_t string_off(const std::string &name) {
                const std::string needle = name + '\0';
                const auto pos = str_.find(needle);
                if (pos != std::string::npos)
                    return static_cast<std::uint32_t>(pos);
                const auto off = str_.size();
                str_ += needle;
                return static_cast<std::uint32_t>(off);
            }

            std::vector<std::byte> st_;
            std::string str_;
        };

        /// Extensions with complete implementation and unit coverage. Keep this
        /// list explicit: having an isa tag alone does not mean it is reportable.
        template <class... Ext>
        std::vector<std::string> isa_extensions() {
            std::vector<std::string> out;
            auto add = [&](bool on, const char *name) {
                if (on)
                    out.emplace_back(name);
            };
            // The modern binding examples include the base "i" extension too.
            add(isa::has<isa::rv32i, Ext...> || isa::has<isa::rv64i, Ext...>, "i");
            add(isa::has<isa::m, Ext...>, "m");
            add(isa::has<isa::a, Ext...>, "a");
            add(isa::has<isa::f, Ext...>, "f");
            add(isa::has<isa::d, Ext...>, "d");
            add(isa::has<isa::c, Ext...>, "c");
            // The binding defines "b" as the combination of all three scalar
            // bitmanip subsets; each individual extension is still listed too.
            add(isa::has<isa::zba, Ext...> && isa::has<isa::zbb, Ext...> &&
                    isa::has<isa::zbs, Ext...>, "b");
            add(isa::has<isa::v, Ext...>, "v");
            add(isa::has<isa::zicsr, Ext...>, "zicsr");
            add(isa::has<isa::zifencei, Ext...>, "zifencei");
            add(isa::has<isa::zicntr, Ext...>, "zicntr");
            add(isa::has<isa::zihpm, Ext...>, "zihpm");
            add(isa::has<isa::zba, Ext...>, "zba");
            add(isa::has<isa::zbb, Ext...>, "zbb");
            add(isa::has<isa::zbs, Ext...>, "zbs");
            add(isa::has<isa::zicond, Ext...>, "zicond");
            add(isa::has<isa::zcb, Ext...>, "zcb");
            add(isa::has<isa::zcmop, Ext...>, "zcmop");
            add(isa::has<isa::zimop, Ext...>, "zimop");
            add(isa::has<isa::zihintpause, Ext...>, "zihintpause");
            add(isa::has<isa::zihintntl, Ext...>, "zihintntl");
            add(isa::has<isa::zfa, Ext...>, "zfa");
            add(isa::has<isa::zfhmin, Ext...>, "zfhmin");
            add(isa::has<isa::zvbb, Ext...>, "zvbb");
            add(isa::has<isa::zvbc, Ext...>, "zvbc");
            add(isa::has<isa::zvfhmin, Ext...>, "zvfhmin");
            add(isa::has<isa::zkt, Ext...>, "zkt");
            add(isa::has<isa::zvkt, Ext...>, "zvkt");
            add(isa::has<isa::supm, Ext...>, "supm");
            add(isa::has<isa::zawrs, Ext...>, "zawrs");
            add(isa::has<isa::zicbom, Ext...>, "zicbom");
            add(isa::has<isa::zicbop, Ext...>, "zicbop");
            add(isa::has<isa::zicboz, Ext...>, "zicboz");
            add(isa::has<isa::zic64b, Ext...>, "zic64b");
            add(isa::has<isa::ziccif, Ext...>, "ziccif");
            add(isa::has<isa::zicclsm, Ext...>, "zicclsm");
            add(isa::has<isa::ziccrse, Ext...>, "ziccrse");
            add(isa::has<isa::ziccamoa, Ext...>, "ziccamoa");
            add(isa::has<isa::za64rs, Ext...>, "za64rs");
            // This implementation's 8-byte reservation granule also satisfies
            // the RVA23U64 Za128rs upper-bound requirement. There is no binding
            // extension name for Za128rs, so report only the registered Za64rs.
            if constexpr (isa::has<isa::sv39, Ext...> || isa::has<isa::sv32, Ext...>)
                out.emplace_back("svade");
            const auto first_multi = std::stable_partition(
                out.begin(), out.end(), [](const std::string& ext) { return ext.size() == 1; });
            std::sort(first_multi, out.end());
            return out;
        }

        template <class... Ext>
        std::string isa_base() {
            if constexpr (isa::has<isa::rv32i, Ext...>)
                return "rv32i";
            if constexpr (isa::has<isa::rv64i, Ext...>)
                return "rv64i";
            return {};
        }

        /// Legacy ISA string: canonical base/letter prefix followed by sorted
        /// multi-letter names separated with underscores.
        template <class... Ext>
        std::string isa_string() {
            std::string s = isa_base<Ext...>();
            for (const auto &ext : isa_extensions<Ext...>()) {
                if (ext == "i" || ext == "zicntr" || ext == "zicsr" ||
                    ext == "zifencei" || ext == "zihpm")
                    continue; // i in the deprecated legacy field implies these extensions
                if (ext.size() == 1)
                    s += ext;
                else {
                    s += '_';
                    s += ext;
                }
            }
            return s;
        }

    } // namespace detail

    /// 从一台虚拟机导出设备树。节点随清单走：没挂的设备没有节点，
    /// 中断号取自设备自报的 irq_source，频率用平台常量。
    template <class... Ext>
    std::vector<std::byte> generate(vm<Ext...> &m) {
        using io_t = typename vm<Ext...>::vio_t;
        detail::blob b;

        b.begin_node("");
        b.prop_cells("#address-cells", {2});
        b.prop_cells("#size-cells", {2});
        b.prop_str("compatible", "riscv-virtio");

        // ---- chosen / aliases：earlycon 的入口 ------------------------------
        if constexpr (io_t::has_devices && isa::has<isa::vio_uart, Ext...>) {
            b.begin_node("chosen");
            b.prop_str("stdout-path", "serial0:115200");
            b.end_node();
            b.begin_node("aliases");
            b.prop_str("serial0", "/soc/uart@10010000");
            b.end_node();
        }

        // ---- cpus：isa 串、MMU 类型、时间基准、cpu 内的中断控制器 ----------
        b.begin_node("cpus");
        b.prop_cells("#address-cells", {1});
        b.prop_cells("#size-cells", {0});
        b.prop_u32("timebase-frequency", static_cast<std::uint32_t>(timebase_freq_hz));
        b.begin_node("cpu@0");
        b.prop_str("device_type", "cpu");
        b.prop_cells("reg", {0});
        b.prop_str("status", "okay");
        b.prop_str("compatible", "riscv");
        b.prop_str("riscv,isa", detail::isa_string<Ext...>());
        b.prop_str("riscv,isa-base", detail::isa_base<Ext...>());
        b.prop_strlist("riscv,isa-extensions", detail::isa_extensions<Ext...>());
        if constexpr (isa::has<isa::zicbom, Ext...>)
            b.prop_u32("riscv,cbom-block-size", 64);
        if constexpr (isa::has<isa::zicbop, Ext...>)
            b.prop_u32("riscv,cbop-block-size", 64);
        if constexpr (isa::has<isa::zicboz, Ext...>)
            b.prop_u32("riscv,cboz-block-size", 64);
        if constexpr (isa::has<isa::sv39, Ext...>)
            b.prop_str("mmu-type", "riscv,sv39");
        if constexpr (isa::has<isa::sv32, Ext...>)
            b.prop_str("mmu-type", "riscv,sv32");
        // 这一条是给读设备树的人看的提示，内核不读它——真正起作用的是
        // 上面 ISA 串末尾的 _svade。两者别只留一个
        b.prop_str("riscv,svade", "");
        b.begin_node("interrupt-controller");
        b.prop_cells("#interrupt-cells", {1});
        b.prop_str("compatible", "riscv,cpu-intc");
        b.prop_str("interrupt-controller", "");
        b.prop_u32("phandle", 2);
        b.end_node();
        b.end_node(); // cpu@0
        b.end_node(); // cpus

        // ---- memory：内核眼里只有高段的 DRAM --------------------------------
        {
            const std::uint64_t size = m.mem().limit() - dram_base;
            b.begin_node("memory@80000000");
            b.prop_str("device_type", "memory");
            b.prop_cells("reg", {0, static_cast<std::uint32_t>(dram_base), 0,
                                 static_cast<std::uint32_t>(size)});
            b.end_node();
        }

        // ---- soc：清单里的每台设备一个节点 -----------------------------------
        b.begin_node("soc");
        b.prop_cells("#address-cells", {2});
        b.prop_cells("#size-cells", {2});
        b.prop_str("compatible", "simple-bus");
        b.prop_empty("ranges");

        if constexpr (io_t::has_devices) {
            m.io().for_each([&](auto &d) {
                using D = std::remove_cvref_t<decltype(d)>;
                if constexpr (std::is_same_v<D, ::cvm2::uart>) {
                    b.begin_node("uart@10010000");
                    b.prop_str("compatible", "ns16550a");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("clock-frequency", 10000000);
                    b.prop_u32("current-speed", 115200);
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::virtio_blk>) {
                    b.begin_node("virtio@10000000");
                    b.prop_str("compatible", "virtio,mmio");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::virtio_rng>) {
                    b.begin_node("virtio@10001000");
                    b.prop_str("compatible", "virtio,mmio");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::virtio_net>) {
                    b.begin_node("virtio@10002000");
                    b.prop_str("compatible", "virtio,mmio");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    // MAC 从配置区读，这里不写 local-mac-address：
                    // 两处都给就多了一个真值，改一处忘一处必然对不上
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::goldfish_rtc>) {
                    b.begin_node("rtc@101000");
                    b.prop_str("compatible", "google,goldfish-rtc");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::plic>) {
                    b.begin_node("plic@c000000");
                    // 多字符串兼容列表：串间以 NUL 分隔，尾部一个终止 NUL
                    b.prop_str("compatible", std::string("sifive,plic-1.0.0") + '\0' + "riscv,plic0");
                    b.prop_cells("#address-cells", {0});
                    b.prop_cells("#interrupt-cells", {1});
                    b.prop_str("interrupt-controller", "");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, 0x60'0000});
                    b.prop_u32("riscv,ndev", 96);
                    // M 与 S 两个上下文的 Supervisor 中断号：context0=M、context1=S
                    b.prop_cells("interrupts-extended", {2, 11, 2, 9});
                    b.prop_u32("phandle", 1);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::msip>) {
                    b.begin_node("aclint-mswi@2000000");
                    b.prop_str("compatible", "riscv,aclint-mswi");
                    b.prop_cells("reg", {0, 0x02000000, 0, 0x4000});
                    b.prop_cells("interrupts-extended", {2, 3});
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::mtimecmp>) {
                    b.begin_node("aclint-mtimer@2004000");
                    b.prop_str("compatible", "riscv,aclint-mtimer");
                    // 两段缺一不可：OpenSBI 按序号取——0 号是比较区、1 号是
                    // 时值区，只有一段会在 timer init 报 NOT_SUPPORTED 起不来
                    b.prop_cells("reg", {0, 0x02004000, 0, 0x7FF8,
                                         0, 0x0200BFF8, 0, 0x8});
                    b.prop_cells("interrupts-extended", {2, 7});
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm2::mtime>) {
                    // 时基寄存器挂在 mtimer 节点里描述过了，这里不重复出节点
                }
            });
        }
        b.end_node(); // soc
        b.end_node(); // 根
        return std::move(b).finish();
    }

} // namespace cvm2::dt
