#pragma once

/// ns16550 兼容串口：控制台的最小形态。
///
/// 寄存器一字节宽、按偏移连续编址（设备树的 reg-shift = 0），
/// 覆盖 Linux 8250 驱动与 earlycon 会碰的那一批：数据、除数、
/// 中断使能、中断识别、FIFO、线路与调制解调器控制、状态、暂存。
/// 发送立即完成——写 THR 就把字节交给宿主，因此 THR 恒为空；
/// 接收由宿主注入，进环形缓冲。
///
/// 接收缓冲深度有意超出规范的 16 字节 FIFO：解释执行的机器中断
/// 延迟以秒计，16 字节的窗口下人手打字都必然溢出丢键。缓冲深度
/// 是实现取舍而非架构语义，溢出位照常报。
///
/// 中断线是电平：接收就绪或发送保持空且对应使能位打开时拉高。
/// 输出去向由宿主定——给了回调就实时转交，没给就攒进内部缓冲。

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "cvm2/core/trap.hpp"

namespace cvm2 {

    class uart {
    public:
        // ---- 平台参数：窗口位置与宽度 ----
        static constexpr std::uint64_t base_addr   = 0x1001'0000;
        static constexpr std::uint64_t window_size = 8;
        /// PLIC 的中断源号；没有控制器时这个号码不参与任何判定
        static constexpr unsigned irq_source = 1;
        /// 接收环形缓冲深度：远大于 16 字节规范值，理由见文件头注释
        static constexpr std::size_t rx_depth = 65536;

        // ---- 寄存器偏移 ----
        static constexpr std::uint32_t reg_data    = 0x0; ///< RBR / THR / DLL
        static constexpr std::uint32_t reg_ier     = 0x1; ///< IER / DLM
        static constexpr std::uint32_t reg_iir_fcr = 0x2; ///< IIR（读）/ FCR（写）
        static constexpr std::uint32_t reg_lcr     = 0x3;
        static constexpr std::uint32_t reg_mcr     = 0x4;
        static constexpr std::uint32_t reg_lsr     = 0x5;
        static constexpr std::uint32_t reg_msr     = 0x6;
        static constexpr std::uint32_t reg_scr     = 0x7;

        // ---- LSR 位 ----
        static constexpr std::uint8_t lsr_dr   = 1u << 0; ///< 接收就绪
        static constexpr std::uint8_t lsr_oe   = 1u << 1; ///< 溢出
        static constexpr std::uint8_t lsr_thre = 1u << 5; ///< 发送保持空
        static constexpr std::uint8_t lsr_temt = 1u << 6; ///< 发送移位空

        // ---- IER 位 ----
        static constexpr std::uint8_t ier_rx   = 1u << 0;
        static constexpr std::uint8_t ier_thre = 1u << 1;

        // ---- IER 之外的 IIR 识别码 ----
        static constexpr std::uint8_t iir_none = 0x01; ///< 无中断挂起
        static constexpr std::uint8_t iir_thre = 0x02;
        static constexpr std::uint8_t iir_rx   = 0x04;

        /// 输出缓冲的上限：宿主一直不取时丢最旧的一半，别让失控的
        /// 客户机把宿主内存吃穿。深度给足，正常引导不会触发裁剪
        static constexpr std::size_t output_limit = 4 * 1024 * 1024;

        using sink_fn = void (*)(void*, char);

        /// 宿主给一个回调就实时收走输出；不给则进内部缓冲
        void attach_sink(void* self, sink_fn fn) noexcept {
            sink_self_ = self;
            sink_      = fn;
        }

        /// 未挂回调时的输出缓冲与清空
        const std::string& output() const noexcept {
            return out_;
        }
        void clear_output() noexcept {
            out_.clear();
        }

        /// 宿主注入一个接收字节。缓冲满时按溢出处理：丢新字节、
        /// 记溢出位——与真实 UART 一致，谁丢了数据软件自己能看出来
        void put_input(std::uint8_t c) noexcept {
            if (rx_count_ == rx_depth) {
                lsr_ |= lsr_oe;
                return;
            }
            rx_[(rx_head_ + rx_count_) % rx_depth] = c;
            ++rx_count_;
            refresh_irq();
        }

        /// 接收就绪；宿主查询用，客户机看 LSR 的同一位
        bool input_pending() const noexcept {
            return rx_count_ != 0;
        }

        /// 中断线电平：对应使能位打开且有可报的事件
        /// THRE 中断是边沿语义：THR 空只挂起一次挂起态，读 IIR 领走后才算清，
        /// 不再重发——真 8250 如此。若做成电平恒高，使能 THRI 的驱动会被
        /// IRQ 风暴活活禁掉整根线（RX 同线陪葬）
        bool irq_line() const noexcept {
            return ((ier_ & ier_rx) != 0 && rx_count_ != 0) ||
                   ((ier_ & ier_thre) != 0 && thre_pending_);
        }

        /// 装配时由总线按源号分一位过来。此后状态一变就自己置位，
        /// 机器每步只比位图，不再逐台问「你的线高不高」
        void attach_irq_lines(std::uint64_t* word, unsigned bit) noexcept {
            irq_word_ = word;
            irq_mask_ = std::uint64_t{1} << bit;
        }

        /// 上电复位：寄存器清空，输出缓冲保持（宿主可能还要翻历史）
        void reset() noexcept {
            ier_ = 0;
            fcr_ = 0;
            lcr_ = 0;
            mcr_ = 0;
            scr_ = 0;
            dll_ = 0;
            dlm_ = 0;
            rx_head_  = 0;
            rx_count_ = 0;
            lsr_     = lsr_thre | lsr_temt;
            thre_pending_ = true;
            refresh_irq();
        }

        // ---- 窗口访问（存储层转发；off 相对窗口基址，一字节宽）----

        template <class T>
        load_result<T> load(std::uint64_t off) {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 1 || off >= window_size)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(read_reg(static_cast<std::uint32_t>(off))), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 1 || off >= window_size)
                return make_trap(memory_fault{off, w, memory_fault::access::store});
            write_reg(static_cast<std::uint32_t>(off), static_cast<std::uint8_t>(v));
            return nullptr;
        }

    private:
        bool dlab() const noexcept {
            return (lcr_ & 0x80) != 0;
        }

        /// 把线电平同步到总线那一位。所有会改变线的地方都得调它：
        /// 收字节、读走字节、写使能、领走 THRE 挂起态、发送完成、复位。
        /// 漏一处就是永久丢中断——位图不会自己回滚
        void refresh_irq() noexcept {
            if (irq_word_ == nullptr)
                return;
            if (irq_line())
                *irq_word_ |= irq_mask_;
            else
                *irq_word_ &= ~irq_mask_;
        }

        std::uint8_t read_reg(std::uint32_t off) {
            switch (off) {
            case reg_data:
                if (dlab())
                    return dll_;
                if (rx_count_ == 0)
                    return 0;
                {
                    const std::uint8_t c = rx_[rx_head_];
                    rx_head_ = (rx_head_ + 1) % rx_depth;
                    --rx_count_;
                    refresh_irq();
                    return c;
                }
            case reg_ier: return dlab() ? dlm_ : ier_;
            case reg_iir_fcr: return read_iir();
            case reg_lcr: return lcr_;
            case reg_mcr: return mcr_;
            case reg_lsr: return read_lsr();
            case reg_msr: return 0xB0; ///< 载波、数据集就绪与允许发送恒在
            default: return scr_;
            }
        }

        /// 识别码按优先级给：接收先于发送；位 0 清零表示有挂起。
        /// 领走 THRE 挂起态：读一次 IIR 后电平落，等 THR 再次空跳变才重挂
        std::uint8_t read_iir() noexcept {
            if ((ier_ & ier_rx) != 0 && rx_count_ != 0)
                return iir_rx;
            if ((ier_ & ier_thre) != 0 && thre_pending_) {
                thre_pending_ = false;
                refresh_irq();
                return iir_thre;
            }
            return static_cast<std::uint8_t>(iir_none | (fcr_ & 0xC0));
        }

        /// 接收就绪是派生状态：缓冲非空就是 DR，读走一个就减一
        std::uint8_t read_lsr() const noexcept {
            return static_cast<std::uint8_t>(lsr_ | (rx_count_ != 0 ? lsr_dr : 0));
        }

        void write_reg(std::uint32_t off, std::uint8_t v) {
            switch (off) {
            case reg_data:
                if (dlab())
                    dll_ = v;
                else
                    transmit(v);
                break;
            case reg_ier:
                if (dlab())
                    dlm_ = v;
                else {
                    ier_ = v;
                    refresh_irq();
                }
                break;
            case reg_iir_fcr: fcr_ = v; break;
            case reg_lcr: lcr_ = v; break;
            case reg_mcr: mcr_ = v; break;
            case reg_scr: scr_ = v; break;
            default: break; ///< LSR 与 MSR 只读，写了也不报错
            }
        }

        void transmit(std::uint8_t c) {
            if (sink_ != nullptr) {
                sink_(sink_self_, static_cast<char>(c));
                thre_pending_ = true; ///< THR 满→空的边沿：THRE 中断重新挂起
                refresh_irq();
                return;
            }
            out_.push_back(static_cast<char>(c));
            if (out_.size() > output_limit)
                out_.erase(0, out_.size() / 2);
            thre_pending_ = true;
            refresh_irq();
        }

        // ---- 寄存器状态 ----
        std::uint8_t ier_ = 0;
        std::uint8_t fcr_ = 0;
        std::uint8_t lcr_ = 0;
        std::uint8_t mcr_ = 0;
        std::uint8_t scr_ = 0;
        std::uint8_t dll_ = 0;
        std::uint8_t dlm_ = 0;
        /// LSR 的可保持部分：发送恒空、溢出 sticky；DR 派生自有没读走的字节
        std::uint8_t lsr_ = lsr_thre | lsr_temt;
        /// 接收环形缓冲：head 是弹出位，count 是在驻数
        std::array<std::uint8_t, rx_depth> rx_ = {};
        std::size_t  rx_head_  = 0;
        std::size_t  rx_count_ = 0;
        /// THRE 中断的挂起态：复位即挂起（THR 空着），被 IIR 读领走后，
        /// 只有发送再次发生（THR 满→空的边沿）才重新挂起
        bool         thre_pending_ = true;

        /// 总线中断位图里属于本设备的那一位；未装配时为空，线状态只在本地算
        std::uint64_t* irq_word_ = nullptr;
        std::uint64_t  irq_mask_ = 0;

        // ---- 宿主侧 ----
        std::string out_;
        void*    sink_self_ = nullptr;
        sink_fn  sink_      = nullptr;
    };

} // namespace cvm2
