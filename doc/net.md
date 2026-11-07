# 用户态网络

## 目标

让客户机在普通用户权限下访问真实网络。不要求特权、不装驱动、
不动内核：guest 的全部 IP 流量由模拟器自己终结，再以宿主身份
用普通 socket 重新发起——与 qemu 的 slirp 同一思路。

## 现状

三层，边界干净：

- **virtio-net 设备**（`cvm/vio/virtio_network/`）：双队列 virtio-mmio，
  只认帧进出，见 virtio 那篇。
- **NAT 本体**（`cvm/net/nat.hpp`）：纯逻辑、零系统头。ARP 全部代答成
  网关 MAC；DHCP 四步完整（guest 拿 10.0.2.15，网关 10.0.2.2，DNS
  10.0.2.3，掩码 /24）；DNS 只答标准查询，转发给宿主解析器取 A 记录，
  AAAA 回空答案让客户机立刻回落；ICMP 只应答网关自己的 echo，去外网
  的 ping 在用户态没有通道，回 destination-unreachable；TCP 转发所有
  出站连接，非阻塞 connect 加每流独立的发送序号（宿主内核的 ISN 从
  外面看不见，guest 看到的序号是本机自编、按字节推进的）。
- **平台绑定**（`tools/net/sock_posix.cpp` / `sock_win.cpp`）：同一个
  `net_host` 函数表的两份实现。差异只有 WSAStartup、closesocket、
  非阻塞开关与错误码三态翻译，全部收在各自文件里；`select` 判非阻塞
  connect 成败时 Windows 必须跟一次 `SO_ERROR`——它对失败的连接也报
  可写，这是那个平台出了名的坑。

序列号翻译的含义要写清楚：每条流一份自编序号意味着**不重传**。guest
的 ACK 只用于推进状态，不做严格校验；宿主侧的丢包直接表现为断流。
这是用户态 NAT 的已知边界：依赖回环质量的网络（本机代理、局域网、
云主机）完全够用，跨公网大文件传输不可靠。

使用：console 设 `CVM_NET=1` 启用，客户机里 DHCP 拿地址后直接用。
不设则设备以链路 down 状态存在，客户机看不见网络，机器行为与从前一致。

## 注意事项

挂上真实后端，整机不再可复现——帧是外部输入。要逐字节复现的场合
必须不设 `CVM_NET`。

`grep -rn "sys/socket\|winsock2\|windows.h" include/` 必须为空：平台
差异只允许出现在 `tools/net/` 的两个绑定文件里。NAT 本体在 Windows 与
Linux 上必须逐位一致，验证入口在验证体系那篇（单元测试里的宿主替身
覆盖 ARP/DHCP/DNS/TCP 全程）。

DNS 阻塞：解析是同步的，宿主 resolver 慢时客户机停在那里等。console
是单线程同步循环，这是设计内的行为，不是卡死。
