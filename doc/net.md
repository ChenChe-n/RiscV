# 用户态网络

## 目标

让客户机在普通用户权限下访问真实网络。不要求特权、不装驱动、
不动内核：guest 的全部 IP 流量由模拟器自己终结，再以宿主身份
用普通 socket 重新发起——与 qemu 的 slirp 同一思路。

## 现状

三层，边界干净：

- **virtio-net 设备**（`cvm2/devices/virtio_network/`）：双队列 virtio-mmio，
  只认帧进出，见 virtio 那篇。
- **NAT 本体**（`cvm2/host/nat.hpp`）：纯逻辑、零系统头。ARP 全部代答成
  网关 MAC；DHCP 四步完整（guest 拿 10.0.2.15，网关 10.0.2.2，DNS
  10.0.2.3，掩码 /24）；DNS 在 10.0.2.3 本地终结，转发给宿主解析器取
  A 记录，AAAA 回空答案让客户机立刻回落，解析失败回 NXDOMAIN；其余
  UDP 按四元组建宿主套接字转发；ICMP 网关 echo 原样照回，外网 echo
  经平台 ICMP 通道代发（见下），通道不可用回 destination-unreachable；
  TCP 转发所有出站连接：非阻塞 connect + 每流自编发送序号 + 发送队列
  重传 + 接收窗口遵守。
- **平台绑定**（`examples/linux-console/net/sock_posix.cpp` / `sock_win.cpp`）：同一个
  `net_host` 函数表的两份实现。差异只有 WSAStartup、closesocket、
  非阻塞开关与错误码三态翻译；`select` 判非阻塞 connect 成败时
  Windows 必须跟一次 `SO_ERROR`——它对失败的连接也报可写。

### TCP 的形状

序列号翻译：宿主内核的 ISN 从外面看不见，guest 看到的发送序号是
本机自编的（SYN 占 1、FIN 占 1、数据按字节推进）。两个方向不对称：

- **guest → 宿主**没有重排缓冲：只接受 `guest_nxt` 起的连续段，且只
  ACK 宿主套接字真正收下的字节（`tcp_send` 收多少确认多少，收不下
  就不确认）。发不进的部分 guest 自己会重传，这就是接收方向的全部
  流控，不需要缓冲乱序段。
- **宿主 → guest**有完整的发送队列：读进 `txq`，按 guest 通告的窗口
  与 MSS 1460 切段发出，发出未确认的字节留在队列里；重复 ACK 三次
  或 RTO（300ms）到点就从队首重传。出口队列满时数据段停手，下一轮
  再发——丢不了。

超时都走 `tick()` 注入的毫秒时基：连接 10s、RTO 300ms（重传 20 次
放弃并 RST）、流空闲 10 分钟、UDP 流空闲 60s、ICMP 在途 3s。

### ICMP 的通道

用户态拿不到原始套接字，外网 echo 借各平台给 ping 的豁免通道：
Linux 用 ICMP datagram socket（`SOCK_DGRAM + IPPROTO_ICMP`，需要
`net.ipv4.ping_group_range` 覆盖当前用户组，内核不给就开不出来）；
Windows 用 `IcmpSendEcho2` 异步事件。两者都是 `net_host` 的可选绑定
（`icmp_ping/icmp_result/icmp_cancel`），绑定缺席或拒绝时 NAT 回
destination-unreachable，诚实报不可达，不假装成功。回应按 NAT 分配
的序号匹配，guest 的 identifier 与序号在回包里原样还原。

## 验证

单元测试 14 项（`tests/unit/host/nat.cpp`）：ARP/DHCP/DNS/NXDOMAIN、TCP
握手双向数据、部分接受与重传去重、MSS 分段、RTO 重传、接收窗口、
半关闭、UDP 双向转发、ICMP 网关与外网。宿主替身的坑记一笔：tcp_recv
读空一个数据块后要把空块弹掉再返回，否则下一次调用误报「对端关闭」。

使用：console 设 `CVM_NET=1` 启用。不设则设备以链路 down 状态存在，
客户机看不见网络，机器行为与从前一致。

## 注意事项

挂上真实后端，整机不再可复现——帧是外部输入。要逐字节复现的场合
必须不设 `CVM_NET`。

`grep -rn "sys/socket\|winsock2\|windows.h" include/` 必须为空：平台
差异只允许出现在 `examples/linux-console/net/` 的两个绑定文件里。NAT 本体在 Windows 与
Linux 上必须逐位一致。

DNS 阻塞：解析是同步的，宿主 resolver 慢时客户机停在那里等。console
是单线程同步循环，这是设计内的行为，不是卡死。

时间注入：NAT 的超时全部依赖 `tick()` 喂进来的毫秒。宿主侧集成时
忘了喂 tick，超时不会触发（now 恒 0），表现为坏流永不回收——集成点
（console 主循环两个 pump 位点）必须先 tick 再 pump。

宿主侧容量：设备与 NAT 都把帧留在大容量暂存里等客户机来取，宿主必须把
虚拟机对象与 NAT 对象放堆上。把它们当栈上局部变量，队列一放大就顶穿默认
栈，症状是启动即崩而不是丢包，容易误判成模拟器缺陷。深度按突发不丢给，
不要为省内存压到会在大流量下丢帧；只有以太 MTU 那几项是协议上限。

校验和与方向：ICMP 的校验和覆盖范围与 TCP/UDP 不同，套用带伪首部的算法
会让回应被客户机内核静默丢弃；ARP 没有校验和，所以这类错误只在 ARP 通了
之后才暴露。回给客户机的段，源必须是它以为的那个对端、目的必须是它自己，
端口方向同理；写成网关或真实外网地址，帧明明发出去了，连接却永远建不起来。
