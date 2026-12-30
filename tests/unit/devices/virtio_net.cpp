// virtio-net 设备验收：设备自己扮演从机，测试扮演驱动与宿主网络两端。
//
// 覆盖的是协议本身，不是某一种后端：驱动侧全部经设备窗口的寄存器访问，
// 数据面全部经 DMA，与真实客户机驱动走的是同一条路径；宿主侧只挂
// net_backend 的两个函数指针，与将来接用户态 NAT 时挂的是同一个接口。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include -I tests tests/unit/devices/virtio_net.cpp

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;
    using cvm2test::check_eq;

    namespace isa = cvm2::isa;
    using net_t   = cvm2::virtio_net;

    constexpr std::uint64_t kBase     = 0x8000'0000;
    constexpr std::uint64_t kMemSize  = 1ull << 22; // 4 MiB
    constexpr std::uint64_t kMemLimit = kBase + kMemSize;

    /// 两条队列各自的环区。深度取八：够覆盖「一次投递多个缓冲」，
    /// 又不至于让内存布局跟着变
    constexpr std::uint16_t kQueueNum = 8;
    constexpr std::uint64_t rx_desc   = 0x8001'0000;
    constexpr std::uint64_t rx_avail  = 0x8001'2000;
    constexpr std::uint64_t rx_used   = 0x8001'3000;
    constexpr std::uint64_t tx_desc   = 0x8001'4000;
    constexpr std::uint64_t tx_avail  = 0x8001'5000;
    constexpr std::uint64_t tx_used   = 0x8001'6000;

    constexpr std::uint64_t tx_buf    = 0x8002'0000;
    constexpr std::uint64_t rx_buf    = 0x8002'1000;
    constexpr std::uint64_t rx_buf2   = 0x8002'2000;

    constexpr std::uint32_t kHdr = net_t::hdr_size;

    static_assert(net_t::irq_source == 4);
    static_assert(net_t::device_id == 1);
    static_assert(net_t::queue_count == 2);

    using vm_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::vio_virtio_net>;
    static_assert(vm_t::windowed);
    static_assert(vm_t::memory_t::window_layout().size() == 1);
    static_assert(vm_t::memory_t::window_layout()[0].base == net_t::base_addr);

    /// 宿主侧网络的替身：形状与将来的 NAT 后端完全一致——两个函数指针、
    /// 一个 void* 上下文。这里只是把帧放进内存队列，不代表设备接口为测试
    /// 让步；换成真实 socket 实现时，设备一行都不用改
    struct host_net {
        std::vector<std::vector<std::uint8_t>> sent;   ///< 设备发出来的帧
        std::deque<std::vector<std::uint8_t>>  incoming; ///< 等着交给设备的帧
        bool                                   refuse = false; ///< 模拟后端队列满
        unsigned                               oversize = 0;   ///< 超长丢弃计数

        static bool on_transmit(void* self, const std::uint8_t* data, std::uint32_t len) {
            auto* h = static_cast<host_net*>(self);
            if (h->refuse)
                return false;
            h->sent.emplace_back(data, data + len);
            return true;
        }

        static std::uint32_t on_receive(void* self, std::uint8_t* buf, std::uint32_t cap) {
            auto* h = static_cast<host_net*>(self);
            if (h->incoming.empty())
                return 0;
            const std::vector<std::uint8_t>& f = h->incoming.front();
            if (f.size() > cap) { // 后端违约时的自保：整帧丢，不截断
                h->incoming.pop_front();
                ++h->oversize;
                return 0;
            }
            std::memcpy(buf, f.data(), f.size());
            const auto n = static_cast<std::uint32_t>(f.size());
            h->incoming.pop_front();
            return n;
        }

        cvm2::net_backend view() {
            return cvm2::net_backend{this, &on_transmit, &on_receive};
        }
    };

    /// 一台装好网卡的机器 + 一个宿主后端，外加按驱动视角操作环的助手。
    /// 握手过程照 virtio 1.0 §3.1 的顺序走一遍，任何一步漏掉后面的
    /// 队列都不会被服务——这正是要测的
    struct fixture {
        // 设备收发队列是深队列，VM 放堆上；栈上只留引用，测试用法不变
        std::unique_ptr<vm_t> m_owner = std::make_unique<vm_t>(kMemLimit);
        vm_t&                 m       = *m_owner;
        host_net   host;
        std::uint16_t rx_idx = 0;
        std::uint16_t tx_idx = 0;

        fixture() {
            auto& dev = net();
            dev.attach_backend(host.view());

            wr(net_t::reg_status, 0); // 复位，回到干净状态
            wr(net_t::reg_status, net_t::st_acknowledge);
            wr(net_t::reg_status, net_t::st_acknowledge | net_t::st_driver);

            // 特性协商：低字只要 MAC 与 STATUS，高位只要 VERSION_1
            wr(net_t::reg_device_features_sel, 0);
            const std::uint32_t lo = rd(net_t::reg_device_features);
            wr(net_t::reg_device_features_sel, 1);
            const std::uint32_t hi = rd(net_t::reg_device_features);
            wr(net_t::reg_driver_features_sel, 0);
            wr(net_t::reg_driver_features, lo & ((1u << 5) | (1u << 16)));
            wr(net_t::reg_driver_features_sel, 1);
            wr(net_t::reg_driver_features, hi & 1u);
            wr(net_t::reg_status,
               net_t::st_acknowledge | net_t::st_driver | net_t::st_features_ok);

            config_queue(net_t::queue_rx, rx_desc, rx_avail, rx_used);
            config_queue(net_t::queue_tx, tx_desc, tx_avail, tx_used);
            wr(net_t::reg_status, net_t::st_acknowledge | net_t::st_driver |
                                      net_t::st_features_ok | net_t::st_driver_ok);
        }

        net_t& net() {
            return m.io().template get<isa::vio_virtio_net>();
        }

        void wr(std::uint32_t off, std::uint32_t v) {
            const cvm2::trap_ptr e =
                m.mem().template store<std::uint32_t>(net_t::base_addr + off, v);
            check(!e, "设备寄存器写失败");
        }

        std::uint32_t rd(std::uint32_t off) {
            const cvm2::load_result<std::uint32_t> r =
                m.mem().template load<std::uint32_t>(net_t::base_addr + off);
            check(!r.err, "设备寄存器读失败");
            return r.value;
        }

        void config_queue(std::uint32_t sel, std::uint64_t desc, std::uint64_t avail,
                          std::uint64_t used) {
            wr(net_t::reg_queue_sel, sel);
            wr(net_t::reg_queue_num, kQueueNum);
            wr(net_t::reg_queue_desc_low, static_cast<std::uint32_t>(desc));
            wr(net_t::reg_queue_desc_high, static_cast<std::uint32_t>(desc >> 32));
            wr(net_t::reg_queue_avail_low, static_cast<std::uint32_t>(avail));
            wr(net_t::reg_queue_avail_high, static_cast<std::uint32_t>(avail >> 32));
            wr(net_t::reg_queue_used_low, static_cast<std::uint32_t>(used));
            wr(net_t::reg_queue_used_high, static_cast<std::uint32_t>(used >> 32));
            wr(net_t::reg_queue_ready, 1);
        }

        void set_desc(std::uint64_t base, unsigned i, std::uint64_t addr, std::uint32_t len,
                      std::uint16_t flags, std::uint16_t next) {
            std::byte b[16] = {};
            std::memcpy(b, &addr, 8);
            std::memcpy(b + 8, &len, 4);
            std::memcpy(b + 12, &flags, 2);
            std::memcpy(b + 14, &next, 2);
            const cvm2::trap_ptr e = m.mem().write(base + 16ull * i, b, 16);
            check(!e, "写描述符失败");
        }

        void push_avail(std::uint64_t base, std::uint16_t& idx, std::uint16_t head) {
            const std::uint16_t slot = static_cast<std::uint16_t>(idx % kQueueNum);
            const cvm2::trap_ptr e1 = m.mem().write(base + 4 + 2ull * slot, &head, 2);
            check(!e1, "写 avail 环失败");
            ++idx;
            const cvm2::trap_ptr e2 = m.mem().write(base + 2, &idx, 2);
            check(!e2, "推进 avail.idx 失败");
        }

        std::uint16_t used_idx(std::uint64_t base) {
            std::uint16_t v = 0;
            const cvm2::trap_ptr e = m.mem().read(base + 2, &v, 2);
            check(!e, "读 used.idx 失败");
            return v;
        }

        std::uint32_t used_len(std::uint64_t base, unsigned slot) {
            std::uint32_t v = 0;
            const cvm2::trap_ptr e = m.mem().read(base + 4 + 8ull * slot + 4, &v, 4);
            check(!e, "读 used 项失败");
            return v;
        }

        std::uint16_t used_id(std::uint64_t base, unsigned slot) {
            std::uint16_t v = 0;
            const cvm2::trap_ptr e = m.mem().read(base + 4 + 8ull * slot, &v, 2);
            check(!e, "读 used 项失败");
            return v;
        }

        void put_bytes(std::uint64_t pa, const void* p, std::size_t n) {
            const cvm2::trap_ptr e = m.mem().write(pa, p, n);
            check(!e, "写内存失败");
        }

        void get_bytes(std::uint64_t pa, void* p, std::size_t n) {
            const cvm2::trap_ptr e = m.mem().read(pa, p, n);
            check(!e, "读内存失败");
        }

        /// 造一帧 60 字节的以太网帧（不含 FCS）：目的 MAC 全 ff、
        /// 源 MAC 取设备 MAC、类型 0x0800，其余按序号填，便于逐字节比对
        static std::vector<std::uint8_t> make_frame(std::uint8_t seed) {
            std::vector<std::uint8_t> f(60, 0);
            std::memset(f.data(), 0xFF, 6);
            f[6] = 0x52;
            f[7] = 0x54;
            f[8] = 0x00;
            f[9] = 0x12;
            f[10] = 0x34;
            f[11] = 0x56;
            f[12] = 0x08;
            f[13] = 0x00;
            for (std::size_t i = 14; i < f.size(); ++i)
                f[i] = static_cast<std::uint8_t>(seed + i);
            return f;
        }
    };

} // namespace

// ---------------------------------------------------------------- 握手与配置区

CVMT_CASE(virtio_net_handshake) {
    fixture f;

    check_eq(f.rd(net_t::reg_magic_value), 0x7472'6976u, "magic 应为 \"virt\"");
    check_eq(f.rd(net_t::reg_version), 2u, "应是 modern 传输层");
    check_eq(f.rd(net_t::reg_device_id), net_t::device_id, "设备号应为 1（network）");
    check_eq(f.rd(net_t::reg_vendor_id), net_t::vendor_id, "厂商号");
    check_eq(f.rd(net_t::reg_queue_num_max), net_t::queue_num_max, "队列深度上限");

    f.wr(net_t::reg_device_features_sel, 0);
    check_eq(f.rd(net_t::reg_device_features), (1u << 5) | (1u << 16),
             "低字只该给 MAC 与 STATUS");
    f.wr(net_t::reg_device_features_sel, 1);
    check_eq(f.rd(net_t::reg_device_features), 1u, "高位只该给 VERSION_1");

    check((f.rd(net_t::reg_status) & net_t::st_failed) == 0, "协商不该失败");
    check((f.rd(net_t::reg_status) & net_t::st_driver_ok) != 0, "DRIVER_OK 应已置起");

    // 没协商 VERSION_1 就置 FEATURES_OK 必须被拦下：这是驱动与设备唯一的
    // 约定点，放过去之后两条队列的语义都不再有保证
    f.wr(net_t::reg_status, 0);
    f.wr(net_t::reg_status, net_t::st_acknowledge | net_t::st_driver);
    f.wr(net_t::reg_driver_features_sel, 0);
    f.wr(net_t::reg_driver_features, 0);
    f.wr(net_t::reg_driver_features_sel, 1);
    f.wr(net_t::reg_driver_features, 0);
    f.wr(net_t::reg_status,
         net_t::st_acknowledge | net_t::st_driver | net_t::st_features_ok);
    check((f.rd(net_t::reg_status) & net_t::st_failed) != 0,
          "缺 VERSION_1 时 FEATURES_OK 应被拒");
}

CVMT_CASE(virtio_net_config_space) {
    fixture f;

    const std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    for (std::uint32_t i = 0; i < 6; ++i) {
        const cvm2::load_result<std::uint8_t> r =
            f.m.mem().template load<std::uint8_t>(net_t::base_addr + net_t::reg_config + i);
        check(!r.err, "配置区应允许逐字节读（Linux 的 virtio_cread_bytes 就这么读）");
        check_eq(r.value, mac[i], "MAC 第 " + std::to_string(i) + " 字节");
    }

    const cvm2::load_result<std::uint16_t> st =
        f.m.mem().template load<std::uint16_t>(net_t::base_addr + net_t::reg_config + 6);
    check(!st.err, "status 应按半字读");
    check((st.value & 1u) != 0, "后端挂上时链路应为 up");

    // 摘掉后端：链路立刻 down，配置代号推进（驱动据此知道要重读配置）
    const std::uint32_t gen = f.rd(net_t::reg_config_generation);
    f.net().detach_backend();
    const cvm2::load_result<std::uint16_t> st2 =
        f.m.mem().template load<std::uint16_t>(net_t::base_addr + net_t::reg_config + 6);
    check((st2.value & 1u) == 0, "没有后端时应报链路 down");
    check(f.rd(net_t::reg_config_generation) != gen, "配置变化应推进代号");

    // 8 字节访问超出配置区宽度：必须报错，不能悄悄返回半截
    const cvm2::load_result<std::uint64_t> wide =
        f.m.mem().template load<std::uint64_t>(net_t::base_addr + net_t::reg_config);
    check(static_cast<bool>(wide.err), "8 字节读配置区应被拒");
}

// ---------------------------------------------------------------- 发送方向

CVMT_CASE(virtio_net_tx) {
    fixture f;

    const std::vector<std::uint8_t> frame = fixture::make_frame(7);
    std::vector<std::uint8_t>       wire(kHdr + frame.size(), 0);
    std::memcpy(wire.data() + kHdr, frame.data(), frame.size());
    f.put_bytes(tx_buf, wire.data(), wire.size());

    f.set_desc(tx_desc, 0, tx_buf, static_cast<std::uint32_t>(wire.size()), 0, 0);
    f.push_avail(tx_avail, f.tx_idx, 0);
    f.wr(net_t::reg_queue_notify, net_t::queue_tx);

    check_eq(f.host.sent.size(), std::size_t{1}, "后端应收到一帧");
    check_eq(f.host.sent[0].size(), frame.size(), "帧长应剥掉 12 字节头");
    check(std::memcmp(f.host.sent[0].data(), frame.data(), frame.size()) == 0,
          "帧内容应与客户机写入的一致");

    check_eq(f.used_idx(tx_used), std::uint16_t{1}, "used 环应推进一项");
    check_eq(f.used_id(tx_used, 0), std::uint16_t{0}, "used.id 应回描述符头");
    check_eq(f.used_len(tx_used, 0), 0u, "TX 方向设备不写缓冲，used.len 应为 0");

    check((f.rd(net_t::reg_interrupt_status) & 1u) != 0, "完成通知应置中断位");
    check(f.net().irq_line(), "中断线应拉高");

    f.wr(net_t::reg_interrupt_ack, 1);
    check_eq(f.rd(net_t::reg_interrupt_status), 0u, "应答后中断位应清掉");
    check(!f.net().irq_line(), "应答后中断线应落下");

    check_eq(f.net().tx_frames(), std::uint64_t{1}, "发送计数");
    check_eq(f.net().tx_dropped(), std::uint64_t{0}, "不该有丢帧");
}

CVMT_CASE(virtio_net_tx_scatter) {
    fixture f;

    // 驱动常把帧拆成「头 + 线性部分 + 分片」几段；设备必须按链顺序拼起来，
    // 而不是只看第一段
    const std::vector<std::uint8_t> frame = fixture::make_frame(0x31);
    std::vector<std::uint8_t>       wire(kHdr + frame.size(), 0);
    std::memcpy(wire.data() + kHdr, frame.data(), frame.size());

    constexpr std::uint32_t first = 26; // 头部 + 16 字节载荷
    f.put_bytes(tx_buf, wire.data(), first);
    f.put_bytes(tx_buf + 0x100, wire.data() + first, wire.size() - first);

    f.set_desc(tx_desc, 0, tx_buf, first, net_t::d_next, 1);
    f.set_desc(tx_desc, 1, tx_buf + 0x100, static_cast<std::uint32_t>(wire.size() - first), 0, 0);
    f.push_avail(tx_avail, f.tx_idx, 0);
    f.wr(net_t::reg_queue_notify, net_t::queue_tx);

    check_eq(f.host.sent.size(), std::size_t{1}, "跨两段的帧应发出去一次");
    check_eq(f.host.sent[0].size(), frame.size(), "拼出来的长度");
    check(std::memcmp(f.host.sent[0].data(), frame.data(), frame.size()) == 0,
          "跨段拼接的内容应与原帧一致");
}

CVMT_CASE(virtio_net_tx_backpressure) {
    fixture f;

    // 后端暂时收不下：帧该留在设备暂存里，不是丢，也不是当成功
    f.host.refuse = true;

    const std::vector<std::uint8_t> frame = fixture::make_frame(3);
    std::vector<std::uint8_t>       wire(kHdr + frame.size(), 0);
    std::memcpy(wire.data() + kHdr, frame.data(), frame.size());
    f.put_bytes(tx_buf, wire.data(), wire.size());

    f.set_desc(tx_desc, 0, tx_buf, static_cast<std::uint32_t>(wire.size()), 0, 0);
    f.push_avail(tx_avail, f.tx_idx, 0);
    f.wr(net_t::reg_queue_notify, net_t::queue_tx);

    check_eq(f.host.sent.size(), std::size_t{0}, "后端拒绝时不该出现在它那里");
    check_eq(f.net().tx_frames(), std::uint64_t{0}, "也不算已发");
    check_eq(f.net().tx_dropped(), std::uint64_t{0}, "更不该算丢帧——缓冲已被消费，帧在暂存里");

    // 缓冲已被消费：驱动视角这一笔请求已经完成
    check_eq(f.used_idx(tx_used), std::uint16_t{1}, "used 环照常推进");

    f.host.refuse = false;
    f.net().pump();
    check_eq(f.host.sent.size(), std::size_t{1}, "后端恢复后应由轮询补发");
    check_eq(f.net().tx_frames(), std::uint64_t{1}, "补发计入发送数");
}

// ---------------------------------------------------------------- 接收方向

CVMT_CASE(virtio_net_rx) {
    fixture f;

    const std::vector<std::uint8_t> frame = fixture::make_frame(0x5A);
    f.host.incoming.push_back(frame);

    f.set_desc(rx_desc, 0, rx_buf, 2048, net_t::d_write, 0);
    f.push_avail(rx_avail, f.rx_idx, 0);

    // 只 pump，不敲门铃：帧是宿主推来的，设备没有「客户机通知有包」这回事。
    // 真实驱动也只在挂新缓冲时 notify，之后就不再敲了
    f.net().pump();

    std::vector<std::uint8_t> got(kHdr + frame.size(), 0xEE);
    f.get_bytes(rx_buf, got.data(), got.size());
    for (std::uint32_t i = 0; i < kHdr; ++i)
        check_eq(got[i], std::uint8_t{0}, "virtio_net_hdr 应清零");
    check(std::memcmp(got.data() + kHdr, frame.data(), frame.size()) == 0,
          "缓冲里应是完整帧");

    check_eq(f.used_idx(rx_used), std::uint16_t{1}, "RX 的 used 环应推进");
    check_eq(f.used_len(rx_used, 0), static_cast<std::uint32_t>(kHdr + frame.size()),
             "used.len 应含头与载荷");
    check((f.rd(net_t::reg_interrupt_status) & 1u) != 0, "收到帧应置中断位");
    check_eq(f.net().rx_frames(), std::uint64_t{1}, "接收计数");
}

CVMT_CASE(virtio_net_rx_scatter) {
    fixture f;

    const std::vector<std::uint8_t> frame = fixture::make_frame(0x77);
    f.host.incoming.push_back(frame);

    // 两块缓冲拼一个可用区：头落在第一块，帧体跨到第二块
    f.set_desc(rx_desc, 0, rx_buf, 32, net_t::d_write | net_t::d_next, 1);
    f.set_desc(rx_desc, 1, rx_buf2, 2048, net_t::d_write, 0);
    f.push_avail(rx_avail, f.rx_idx, 0);
    f.net().pump();

    std::vector<std::uint8_t> tail(frame.size() - (32 - kHdr));
    f.get_bytes(rx_buf2, tail.data(), tail.size());
    check(std::memcmp(tail.data(), frame.data() + (32 - kHdr), tail.size()) == 0,
          "跨缓冲的帧体应接得上");
    check_eq(f.used_idx(rx_used), std::uint16_t{1}, "一条链只算一项");
}

CVMT_CASE(virtio_net_rx_short_buffer) {
    fixture f;

    const std::vector<std::uint8_t> frame = fixture::make_frame(0x11);
    f.host.incoming.push_back(frame);

    // 缓冲只够 40 字节，装不下 70。规范不允许截断：截断的帧在客户机里
    // 会变成校验和错误，比丢包难查
    f.set_desc(rx_desc, 0, rx_buf, 40, net_t::d_write, 0);
    f.push_avail(rx_avail, f.rx_idx, 0);
    f.net().pump();

    check_eq(f.used_idx(rx_used), std::uint16_t{1}, "这个缓冲应被归还");
    check_eq(f.used_len(rx_used, 0), 0u, "归还时长度为 0，表示什么都没写");
    check_eq(f.net().rx_short(), std::uint64_t{1}, "缓冲不足应计数");
    check_eq(f.net().rx_frames(), std::uint64_t{0}, "帧不该被算作已收");
    check_eq(f.net().rx_dropped(), std::uint64_t{0}, "帧也不该被丢——它还在暂存里");

    // 驱动重新挂一个够大的缓冲，帧应该补投出去
    f.set_desc(rx_desc, 1, rx_buf, 2048, net_t::d_write, 0);
    f.push_avail(rx_avail, f.rx_idx, 1);
    f.net().pump();

    check_eq(f.used_idx(rx_used), std::uint16_t{2}, "第二个缓冲应被填上");
    check_eq(f.used_len(rx_used, 1), static_cast<std::uint32_t>(kHdr + frame.size()),
             "补投的长度");
    check_eq(f.net().rx_frames(), std::uint64_t{1}, "补投计入接收数");

    std::vector<std::uint8_t> got(kHdr + frame.size());
    f.get_bytes(rx_buf, got.data(), got.size());
    check(std::memcmp(got.data() + kHdr, frame.data(), frame.size()) == 0,
          "补投的内容应与原帧一致");
}

CVMT_CASE(virtio_net_rx_backlog) {
    fixture f;

    // 后端一次塞十帧、客户机一个缓冲都没挂。暂存是深队列，十帧全部
    // 搬进来由设备背着；后端队列空出来才能继续收，避免 socket 侧丢包
    for (std::uint8_t i = 0; i < 10; ++i)
        f.host.incoming.push_back(fixture::make_frame(i));

    f.net().pump();
    check_eq(f.net().rx_dropped(), std::uint64_t{0}, "设备不该主动丢帧");
    check(f.host.incoming.empty(), "十帧应全被暂存吸收");
    check_eq(f.net().rx_frames(), std::uint64_t{0}, "没有缓冲时一帧都投不出去");

    // 挂八个缓冲：暂存里的八帧全部投出
    for (std::uint16_t i = 0; i < 8; ++i) {
        f.set_desc(rx_desc, i, rx_buf, 2048, net_t::d_write, 0);
        f.push_avail(rx_avail, f.rx_idx, i);
    }
    f.net().pump();
    check_eq(f.net().rx_frames(), std::uint64_t{8}, "暂存里的八帧应全部投出");
    check_eq(f.used_idx(rx_used), std::uint16_t{8}, "used 环应对应八项");

    // 再挂两个：暂存里剩下那两帧补投出去，全程零丢弃
    for (std::uint16_t i = 0; i < 2; ++i) {
        f.set_desc(rx_desc, static_cast<unsigned>(8 + i), rx_buf, 2048, net_t::d_write, 0);
        f.push_avail(rx_avail, f.rx_idx, static_cast<std::uint16_t>(8 + i));
    }
    f.net().pump();
    check_eq(f.net().rx_frames(), std::uint64_t{10}, "十帧最终都应投出");
    check_eq(f.net().rx_dropped(), std::uint64_t{0}, "全程零丢弃");
    check(f.host.incoming.empty(), "后端应已被取空");
}

CVMT_CASE(virtio_net_rx_deep_backlog) {
    fixture f;

    // 五百帧突发远超任何「够用」的小队列：暂存必须整批吸收、后端清空，
    // 一帧都不许主动丢。深度是设备内部参数，测试不写死具体数值
    constexpr std::size_t burst = 512;
    for (std::size_t i = 0; i < burst; ++i)
        f.host.incoming.push_back(fixture::make_frame(static_cast<std::uint8_t>(i)));

    f.net().pump();
    check_eq(f.net().rx_dropped(), std::uint64_t{0}, "大突发也不该主动丢帧");
    check(f.host.incoming.empty(), "五百帧应全被暂存吸收");

    // 挂上缓冲后暂存开始出料，深度不影响投递语义
    for (std::uint16_t i = 0; i < 8; ++i) {
        f.set_desc(rx_desc, i, rx_buf, 2048, net_t::d_write, 0);
        f.push_avail(rx_avail, f.rx_idx, i);
    }
    f.net().pump();
    check_eq(f.net().rx_frames(), std::uint64_t{8}, "暂存里的帧应投出八帧");
    check_eq(f.net().rx_dropped(), std::uint64_t{0}, "全程零丢弃");
}

// ---------------------------------------------------------------- 队列与边界

CVMT_CASE(virtio_net_queue_select) {
    fixture f;

    // queue_sel 越界时写入必须落空：不能污染两条真队列，也不能越界写
    f.wr(net_t::reg_queue_sel, 9);
    f.wr(net_t::reg_queue_num, 1);
    f.wr(net_t::reg_queue_desc_low, 0xDEAD'0000);
    f.wr(net_t::reg_queue_ready, 0);

    f.wr(net_t::reg_queue_sel, 0);
    check_eq(f.rd(net_t::reg_queue_ready), 1u, "越界写不该清掉 RX 的 ready");
    f.wr(net_t::reg_queue_sel, 1);
    check_eq(f.rd(net_t::reg_queue_ready), 1u, "越界写不该清掉 TX 的 ready");

    // 两条队列仍然各自工作：发一帧、收一帧都通
    const std::vector<std::uint8_t> frame = fixture::make_frame(1);
    std::vector<std::uint8_t>       wire(kHdr + frame.size(), 0);
    std::memcpy(wire.data() + kHdr, frame.data(), frame.size());
    f.put_bytes(tx_buf, wire.data(), wire.size());
    f.set_desc(tx_desc, 0, tx_buf, static_cast<std::uint32_t>(wire.size()), 0, 0);
    f.push_avail(tx_avail, f.tx_idx, 0);
    f.wr(net_t::reg_queue_notify, net_t::queue_tx);
    check_eq(f.host.sent.size(), std::size_t{1}, "越界写之后 TX 仍应正常");

    f.host.incoming.push_back(fixture::make_frame(2));
    f.set_desc(rx_desc, 0, rx_buf, 2048, net_t::d_write, 0);
    f.push_avail(rx_avail, f.rx_idx, 0);
    f.net().pump();
    check_eq(f.net().rx_frames(), std::uint64_t{1}, "越界写之后 RX 仍应正常");
}

CVMT_CASE(virtio_net_mac_override) {
    fixture f;

    const std::uint8_t mac[6] = {0x02, 0x00, 0x00, 0xAB, 0xCD, 0xEF};
    f.net().set_mac(mac);
    for (std::uint32_t i = 0; i < 6; ++i) {
        const cvm2::load_result<std::uint8_t> r =
            f.m.mem().template load<std::uint8_t>(net_t::base_addr + net_t::reg_config + i);
        check_eq(r.value, mac[i], "改过的 MAC 应立刻从配置区读到");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
