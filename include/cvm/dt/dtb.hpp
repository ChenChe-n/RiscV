#pragma once

/// 设备树生成：从扩展清单与窗口布局导出扁平设备树（DTB）。
/// 这是「设备树是布局的序列化视图而不是输入」的兑现——清单里有什么，
/// 树里就写什么；清单裁掉一台设备，树里连节点都不出现。
/// 产物交给固件放进 a1，内核按自己的方式解析。Linux 的约定都在这里
/// 固化：DRAM 基址 0x8000_0000、riscv,svade（A/D 位软件管）、
/// stdout-path 指向串口。

#include <cstdint>
#include <cstring>
#include <type_traits>
#include <string>
#include <vector>

#include "cvm/time.hpp"
#include "cvm/vio/bus.hpp"
#include "cvm/vm/vm.hpp"

namespace cvm::dt {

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

        /// riscv,isa 串：基础位宽 + 字母 + 本库真正实现的扩展名。
        /// 只声明做了的——内核靠它选路径，多写一个就是撒谎
        template <class... Ext>
        std::string isa_string() {
            std::string s;
            if constexpr (isa::has<isa::rv32i, Ext...>)
                s = "rv32i";
            if constexpr (isa::has<isa::rv64i, Ext...>)
                s = "rv64i";
            if constexpr (isa::has<isa::m, Ext...>)
                s += 'm';
            if constexpr (isa::has<isa::a, Ext...>)
                s += 'a';
            if constexpr (isa::has<isa::f, Ext...>)
                s += 'f';
            if constexpr (isa::has<isa::d, Ext...>)
                s += 'd';
            if constexpr (isa::has<isa::c, Ext...>)
                s += 'c';
            if constexpr (isa::has<isa::v, Ext...>)
                s += 'v';
            if constexpr (isa::has<isa::mode_s, Ext...>)
                s += 's';
            if constexpr (isa::has<isa::mode_u, Ext...>)
                s += 'u';
            auto add = [&](bool on, const char *name) {
                if (on) {
                    s += '_';
                    s += name;
                }
            };
            add(isa::has<isa::zicsr, Ext...>, "zicsr");
            add(isa::has<isa::zifencei, Ext...>, "zifencei");
            add(isa::has<isa::zicntr, Ext...>, "zicntr");
            add(isa::has<isa::zihpm, Ext...>, "zihpm");
            add(isa::has<isa::smstateen, Ext...>, "smstateen");
            add(isa::has<isa::sstc, Ext...>, "sstc");
            // A/D 位：本库在页表遍历时检查，缺了就让客户机自己置位再重试
            // （见 vram/sv39 的 check_permission）。规范把「不做硬件更新」
            // 这件事本身定义成 svade 扩展，必须写进 ISA 串里内核才认：
            // 只写个 riscv,svade 属性，内核不会去读，于是它按「硬件会更新
            // A/D」处理，收到这个 fault 判成 spurious，直接给进程 SIGSEGV
            add(isa::has<isa::sv39, Ext...> || isa::has<isa::sv32, Ext...>, "svade");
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
                if constexpr (std::is_same_v<D, ::cvm::uart>) {
                    b.begin_node("uart@10010000");
                    b.prop_str("compatible", "ns16550a");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("clock-frequency", 10000000);
                    b.prop_u32("current-speed", 115200);
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm::virtio_blk>) {
                    b.begin_node("virtio@10000000");
                    b.prop_str("compatible", "virtio,mmio");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm::virtio_rng>) {
                    b.begin_node("virtio@10001000");
                    b.prop_str("compatible", "virtio,mmio");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm::virtio_net>) {
                    b.begin_node("virtio@10002000");
                    b.prop_str("compatible", "virtio,mmio");
                    b.prop_cells("reg", {0, static_cast<std::uint32_t>(D::base_addr),
                                         0, static_cast<std::uint32_t>(D::window_size)});
                    b.prop_u32("interrupt-parent", 1);
                    b.prop_u32("interrupts", D::irq_source);
                    // MAC 从配置区读，这里不写 local-mac-address：
                    // 两处都给就多了一个真值，改一处忘一处必然对不上
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm::plic>) {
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
                } else if constexpr (std::is_same_v<D, ::cvm::msip>) {
                    b.begin_node("aclint-mswi@2000000");
                    b.prop_str("compatible", "riscv,aclint-mswi");
                    b.prop_cells("reg", {0, 0x02000000, 0, 0x4000});
                    b.prop_cells("interrupts-extended", {2, 3});
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm::mtimecmp>) {
                    b.begin_node("aclint-mtimer@2004000");
                    b.prop_str("compatible", "riscv,aclint-mtimer");
                    // 两段缺一不可：OpenSBI 按序号取——0 号是比较区、1 号是
                    // 时值区，只有一段会在 timer init 报 NOT_SUPPORTED 起不来
                    b.prop_cells("reg", {0, 0x02004000, 0, 0x7FF8,
                                         0, 0x0200BFF8, 0, 0x8});
                    b.prop_cells("interrupts-extended", {2, 7});
                    b.end_node();
                } else if constexpr (std::is_same_v<D, ::cvm::mtime>) {
                    // 时基寄存器挂在 mtimer 节点里描述过了，这里不重复出节点
                }
            });
        }
        b.end_node(); // soc
        b.end_node(); // 根
        return std::move(b).finish();
    }

} // namespace cvm::dt
