#pragma once

#include <cstdint>
#include <type_traits>

namespace cvm2::isa {

/// RISC-V 扩展标签。这里只固化「名字」，不承诺实现：
    /// 带不带状态看寄存器组的特化，带不带指令看指令集合的特化。
    /// 两者都没特化的标签就是「已在册、待实现」，加名字本身零成本。
    /// 清单只收 RVA23 规定的扩展，按功能与模块分组，可选扩展等确定要用时再加。

        // ====================================================================
        // 基础 ISA：决定 XLEN 与整数指令的底座，必须且只能选一个
        // ====================================================================

        /// 32 位基础整数指令集：40 条整数计算与控制转移指令，XLEN = 32
        struct rv32i {};
        /// 64 位基础整数指令集：RV32I 全集加 64 位访存与移位变体，XLEN = 64
        struct rv64i {};

        // ====================================================================
        // 特权模式：不是指令扩展，决定可见的 CSR 与寻址方式
        //
        // 依赖关系（特权规范卷 II）：实现某个特权级，就必须实现它下面所有的级。
        //   M 独立存在；U 依赖 M；S 同时依赖 M 与 U。
        // 非法组合由 cpu.hpp 的静态断言拦下：M+S（有监督无用户）、单 S。
        //
        // M 恒在，是所有组合赖以成立的地基：任何配置都有机器级，没有开关能关掉它。
        // 所谓「M 的开关」切换的是 M 的职责由谁履行——
        //   zicsr 与 mode_s / mode_u 都未启用：M 由宿主模拟，异常与中断经 step()
        //   的返回值原样交还宿主自行处理，机器内没有陷入交付；
        //   启用之后：M 在虚拟机内处理，陷入交付链路落到 mepc / mtvec 上。
        // 除此之外的一切组合都依赖「M 恒存在」这一假设。
        // ====================================================================

        /// 用户模式（特权级 0）。出现即有用户级：状态字多出用户态位宽，
        /// 页表多出用户页那一套规则。依赖 M（恒在），可单独启用
        struct mode_u {};
        /// 监督模式（特权级 1）。出现即有监督级：半套控制状态寄存器、
        /// 监督级返回、两级分页的开关。依赖 M 与 U，两者缺一即为非法组合
        struct mode_s {};
        /// 机器模式（特权级 3）。机器级恒在，这个标签不带来任何状态，
        /// 只为把三档写齐时读起来完整
        struct mode_m {};

        // ====================================================================
        // 单字母非特权扩展：RVA23 强制的是 M / A / F / D / C，V 亦强制
        // ====================================================================

        /// 整数乘除：MUL/MULH/DIV/REM 及其 W 变体，复用整数寄存器组
        struct m {};
        /// 原子指令：LR/SC 保留链与十来条 AMO 读改写；引入保留集状态
        struct a {};
        /// 单精度浮点：引入 32 个浮点寄存器与浮点状态位（mstatus.FS）
        struct f {};
        /// 双精度浮点：复用 f 的浮点寄存器组，因此依赖 f
        struct d {};
        /// 压缩指令：16 位编码与 32 位混排；不引入状态，只决定取指宽度与指令表内容
        struct c {};
        /// 向量扩展（RVV 1.0）：向量寄存器组与 vsetvl 一族；
        /// 下面的 Zve* 与 Zvl* 是它的配置子集，不单独设标签
        struct v {};

        // ====================================================================
        // 控制状态与计数器：特权架构与观测能力的地基
        // ====================================================================

        /// CSR 读写指令（CSRRW/CSRRS/CSRRC 及立即数变体）。
        /// 特权级的全部可编程状态都经它落地，没有它模式切换与陷入无从谈起
        struct zicsr {};
        /// 指令流屏障 FENCE.I：自修改代码同步取指与存储的可见性
        struct zifencei {};
        /// 基础计数器：cycle / time / instret 三个只读计数器；引入状态，不引入指令
        struct zicntr {};
        /// Smstateen：状态使能寄存器（mstateen/sstateen）。寄存器面是全的，
        /// 门控语义暂无可把守的状态——见 reg/stateen.hpp
        struct smstateen {};
        /// 硬件性能计数器：mhpmcounter3…31 及其事件选择与使能寄存器
        struct zihpm {};

        // ====================================================================
        // 位操作：合称「B」，没有独立的 b 扩展
        // ====================================================================

        /// 地址生成位操作：sh1add / sh2add / sh3add 及 W 变体
        struct zba {};
        /// 基本位操作：andn / clz / ctz / rotate / min-max / pack 等约三十条
        struct zbb {};
        /// 单位操作：bset / bclr / binv / bext 及立即数变体
        struct zbs {};

        // ====================================================================
        // 提示与杂项标量：RVA23 强制的收尾部分
        // ====================================================================

        /// PAUSE 提示指令：向实现声明自旋等待，可省电亦可当空操作
        struct zihintpause {};
        /// 非时间局部性提示 NTL：声明后续访存的局部性预期，供预取策略参考
        struct zihintntl {};
        /// 条件指令：czero.eqz / czero.nez，用无分支写法置零，消除分支预测失败
        struct zicond {};
        /// 可能是操作的指令（hint 类）：当前读作零，将来可实现为真实操作
        struct zimop {};
        /// 压缩版可能是操作的指令；与 zimop 同族，编码在 16 位空间
        struct zcmop {};
        /// 附加压缩指令：压缩访存与位操作；Zbb、Zba、M 按具体指令分别依赖
        struct zcb {};
        /// 额外浮点指令：立即数装载 fli、min-max、roundint、fclassm 等，依赖 f
        struct zfa {};
        /// 半精度最小浮点：半精度的装载存储与转换，不含算术运算，依赖 f
        struct zfhmin {};
        /// 平台承诺：标量密码核心循环执行时间与数据无关（常数时间）
        struct zkt {};
        /// 等待保留集指令：WRS.NTO / WRS.STO，比 wfi 更细的等待语义
        struct zawrs {};

        // ====================================================================
        // 缓存块管理：指令类产生指令，约束类只是平台承诺
        // ====================================================================

        /// 缓存块清理与无效化指令：clean / invalidate，供一致性维护用
        struct zicbom {};
        /// 缓存块预取指令：prefetch.r / prefetch.w / prefetch.i
        struct zicbop {};
        /// 缓存块清零指令：直接把整块清零，免开 B 或 memset
        struct zicboz {};
        /// 平台承诺：缓存块 64 字节且自然对齐
        struct zic64b {};
        /// 平台承诺：LR/SC 保留集连续、自然对齐且不大于 64 字节
        struct za64rs {};

        // ====================================================================
        // 内存区域保证：纯平台约束，不产生指令也不产生状态，只需承认
        // ====================================================================

        /// 平台承诺：主存支持取指，自然对齐的 2 的幂宽度取指是原子的
        struct ziccif {};
        /// 平台承诺：主存的保留集进度保证为 RsrvEventual
        struct ziccrse {};
        /// 平台承诺：主存支持 A 的全部 AMO 操作
        struct ziccamoa {};
        /// 平台承诺：主存支持非对齐 load / store
        struct zicclsm {};

        // ====================================================================
        // 向量子集：向量扩展隐含的配置组
        // ====================================================================

        /// 向量半精度最小浮点：向量侧的半精度转换与访存
        struct zvfhmin {};
        /// 向量基本位操作：向量版的 B 族操作
        struct zvbb {};
        /// 向量 64 位无进位乘法。
        struct zvbc {};
        /// 向量常数时间承诺：向量指令执行时间与数据值无关（密码用途）
        struct zvkt {};

        // ====================================================================
        // 地址翻译：决定内存子系统的翻译策略
        // ====================================================================

        /// 裸地址模式（satp MODE=0）：恒等翻译，分页可整体关闭
        struct svbare {};
        /// 三级分页：39 位虚拟地址、4 KB 页，64 位机器的操作系统形态
        struct sv39 {};
        /// 两级分页：32 位虚拟地址、4 KB 页；64 位清单里没有它，三种地址模式需要它
        struct sv32 {};

        // ====================================================================
        // 系统态扩展：监督模式的补充能力
        // ====================================================================

        /// 页表项 A/D 位由软件管理：硬件只检查不置位，置位动作留给软件
        struct svade {};
        /// 页表项内存类型：PBMT 两位把页标成非缓存 / I/O 或 PMA 直通
        struct svpbmt {};
        /// 页表项 NAPOT 编码：连续自然对齐的幂次大页
        struct svnapot {};
        /// 细粒度翻译失效：SINVAL.VMA 与 SFENCE.W.INVAL / SFENCE.INVAL.IR
        struct svinval {};
        /// 监督定时器中断：menvcfg.STCE 打开后 stimecmp 直接驱动 STIP，
        /// 不必托机器模式代发；低特权级访问比较值还要 mcounteren.TM 放行
        struct sstc {};
        /// 性能计数器溢出：overflow 中断位 LCOFIP 与计数器的监督级委托
        struct sscofpmf {};

        // ====================================================================
        // 平台承诺与字段强制（系统态）：约束实现质量，不引入指令
        // ====================================================================

        /// 承诺：sstatus 的 UXL 字段支持 64 位（监督级可放宽用户态位宽）
        struct ssu64xl {};
        /// 指针遮蔽的监督级支持：senvcfg 的 PMM 字段与 sspm控制
        struct ssnpm {};
        /// stateen 寄存器的监督级视图：sstateen0…15，控制低特权级对扩展状态的可见性
        struct ssstateen {};
        /// 平台承诺：页表读取经缓存一致的主存（翻译不需要软件维护一致性）
        struct ssccptr {};
        /// 强制：stvec 支持直接向量模式（delegated 陷入跳基址，不查向量表）
        struct sstvecd {};
        /// 强制：stval 必须为所有陷入写值（不许以「未实现」为由读零）
        struct sstvala {};
        /// 强制：scounteren 的每一位在对应 mcounteren 位为 1 时必须可写
        struct sscounterenw {};

        // ====================================================================
        // 宿主观测：只给调试、性能统计与日志使用，不改变客户机 ISA。
        // 每个标签独立裁切；未启用时不引入状态、分支或回调。
        // ====================================================================

        /// 单步生命周期计数：尝试、退休、陷阱与 WFI 等待
        struct dbg_steps {};
        /// 取指、翻译缓存命中/未命中与页表遍历统计
        struct dbg_translate {};
        /// 物理访存与设备窗口访问统计
        struct dbg_memory {};
        /// PMP、权限复查与访问失败统计
        struct dbg_protection {};
        /// 中断采样、线变化、仲裁与交付统计
        struct dbg_interrupt {};
        /// 陷阱分类与交付路径统计
        struct dbg_trap {};
        /// 已执行指令的 opcode / funct3 / funct7 分布
        struct dbg_decode {};
        /// Context, fence, translation and JIT invalidation diagnostic counters
        struct dbg_context_diag {};
        /// virtio 请求、DMA 和队列处理统计
        struct dbg_virtio {};
        /// 宿主回调日志；启用后由宿主提供事件接收器
        struct dbg_log {};

        // ====================================================================
        // Hypervisor（RVA23 可选，未实现）：HS 模式与两级地址翻译
        // ====================================================================

        /// Hypervisor 扩展：HS 模式、hgatp 两级翻译与访存类指令整族
        struct h {};
        /// 强制：hgatp 的 MODE 字段支持全部编码（含裸模式）
        struct shgatpa {};
        /// 强制：hcounteren 的可写性承诺，与 sscounterenw 同族
        struct shcounterenw {};
        /// 强制：htval 必须为两级翻译陷入写值
        struct shtvala {};
        /// 强制：vstvec 支持直接向量模式
        struct shvstvecd {};
        /// 强制：vstval 必须为陷入写值
        struct shvstvala {};

        // ====================================================================
        // 设备与虚拟 I/O：ISA 在这里预留 vio 的部分。
        // 每个设备一个标签，清单里写不写决定 vio 装不装配它；
        // 设备不引入指令，只有状态与一段内存映射窗口
        // ====================================================================

        /// 设备标签的共同基类：所有 vio_* 标签都从它派生。
        /// 「清单里有没有设备」「设备依赖 zicsr」按基类识别，加新设备
        /// 不必回头逐个枚举标签
        struct vio_device_tag {};

        /// virtio 块设备：virtio-mmio 传输层上的 modern（1.0）split ring。
        /// 控制面是 4 KiB 寄存器窗口，数据面由设备直接读写客户机物理内存（DMA）。
        /// 依赖 zicsr——没有控制状态寄存器，设备中断就无处落地
        struct vio_virtio_blk : vio_device_tag {};

        /// virtio 熵源：同一传输层的单队列设备，驱动放一块可写缓冲、
        /// 设备填宿主随机数。给内核一个可信熵源，收熵的慢路径不必走
        struct vio_virtio_rng : vio_device_tag {};

        /// virtio 网卡：同一传输层的双队列设备（0 号接收、1 号发送），
        /// 帧经两条 split ring 进出，宿主侧接一个网络后端（用户态 NAT 或
        /// TAP）。它只在显式装配后端时才通网，也因此是唯一会让整台机器
        /// 失去可复现性的设备——默认不进清单
        struct vio_virtio_net : vio_device_tag {};

        /// 平台时基 mtime：8 字节只读 MMIO 寄存器，取宿主单调时钟按固定频率
        /// 折算的真实时间。启用后 CSR 的 time / timeh 与定时器判定都改读它，
        /// 未启用则仍读计数器组那份时基。它与 zicntr 互补：那个给 CSR 接口，
        /// 这个给平台时基，设备本身不产生中断
        struct vio_mtime : vio_device_tag {};

        /// 机器级定时器比较值 mtimecmp：8 字节可写 MMIO 寄存器，客户机写它
        /// 就是在写总线里的比较值，到点由平台时基置起 MTIP。与 vio_mtime
        /// 各自独立启停：只挂比较值时，定时器按计数器组那份时基判定
        struct vio_mtimecmp : vio_device_tag {};

        /// ns16550 兼容串口：8 字节寄存器窗口，发送给宿主、接收来自宿主，
        /// 接收就绪可以置中断。控制台的最小形态，也是裸机阶段唯一能
        /// 「看见东西」的通道。依赖 zicsr——中断要经特权交付
        struct vio_uart : vio_device_tag {};

        /// 外部中断控制器 PLIC：挂上之后设备中断线不再直连机器外部中断位，
        /// 而是按源号进控制器，由使能、优先级与阈值仲裁后分别交付机器级与
        /// 监督级；claim / complete 的认领语义也落在这里。依赖 zicsr
        struct vio_plic : vio_device_tag {};

        /// 机器级软件中断 msip：4 字节 MMIO 寄存器，写非零置起 MSIP、
        /// 写零清掉。SBI 的核间通知与内核的重调度信号都从这里走
        struct vio_msip : vio_device_tag {};

        /// Goldfish 墙上时钟：与 QEMU virt 同址的 RTC，给内核提供可信的
        /// 初始实时钟，时间以纳秒计；闹钟经源 5 走中断线
        struct vio_goldfish_rtc : vio_device_tag {};

        /// 平台约束：推测执行下的内存权限模型（按需选择模型，不引入指令）
        struct supm {};

        /// 标签是否在扩展列表里；供 memory / vio 推导策略用
        template <class E, class... Ext>
        inline constexpr bool has = (std::is_same_v<E, Ext> || ...);

        /// 清单里是否出现了任意设备标签。设备各自的窗口、总线形态与中断线
        /// 都由设备清单推导，这里只负责「有没有」这一层
        template <class... Ext>
        inline constexpr bool has_device = (std::is_base_of_v<vio_device_tag, Ext> || ...);

} // namespace cvm2::isa

namespace cvm2::detail {

    /// 扩展的静态属性；未特化即不贡献位宽
    template <class E>
    struct isa_traits {
        static constexpr std::uint32_t xlen = 0;
    };
    template <>
    struct isa_traits<::cvm2::isa::rv32i> {
        static constexpr std::uint32_t xlen = 32;
    };
    template <>
    struct isa_traits<::cvm2::isa::rv64i> {
        static constexpr std::uint32_t xlen = 64;
    };

    /// 扩展列表决定的 XLEN：取各标签贡献的最大值。寄存器组在不认识 vcpu 的地方
    /// 也要知道位宽（mstatus 的 UXL、32 位的高半部视图都按它写），故放在这里
    template <class... Ext>
    inline constexpr std::uint32_t xlen_v = [] {
        std::uint32_t m = 0;
        ((m = isa_traits<Ext>::xlen > m ? isa_traits<Ext>::xlen : m), ...);
        return m;
    }();
} // namespace cvm2::detail
