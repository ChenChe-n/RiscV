#pragma once

/// 特权模式：用户、监督、机器三级。
///
/// 编码与状态字里存的那两位一致，所以「切换级别」就是搬一个字节，
/// 比较之前不必再换算一次。数值大即权限高，判「够不够」是一次整数比较。
///
/// 同一件事在两个层面出现：编译期它是扩展清单里的标签（这台机器有没有这一级），
/// 运行期它是此刻在哪一级。两层共用一组名字，读配置与读代码时不必来回对照。
/// 标签那一半在扩展清单里，前缀相同、限定名不同，因此不会撞名。
///
/// 机器模式没有「关掉」这回事：宿主就是机器模式的固件，没有它连陷入都无处交付。
/// 清单里那个标签只为把三档写齐时读起来完整，不带来任何状态。

#include <cstdint>

namespace cvm::detail {

    /// 保留编码 2 不用：编码要与状态字对齐，所以 U 与 S 之间不留、S 与 M 之间留空
    enum class mode : std::uint8_t {
        u = 0,
        s = 1,
        m = 3,
    };

    inline constexpr mode mode_u = mode::u;
    inline constexpr mode mode_s = mode::s;
    inline constexpr mode mode_m = mode::m;

} // namespace cvm::detail
