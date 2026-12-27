#pragma once

/// 裸机 ELF 的库侧装载：解析镜像、拷段、指入口，宿主一次调用完成。
/// 这是 vm 的自动化装载接口——宿主只给路径，段与入口由库处理。
///
/// 目标位宽由 ELF 头自己决定；段地址取物理负载地址而非虚拟地址：
/// 内核映像的虚拟地址在高半区，物理落点只写在 p_paddr——启动装载按物理做。
/// 错误用返回值传递，现场用字段描述，不拼文本、不抛异常。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "cvm2/machine/machine.hpp"

namespace cvm2::load {

    struct segment {
        std::uint64_t addr   = 0; ///< 物理负载地址
        std::uint64_t offset = 0; ///< 文件内偏移
        std::uint64_t filesz = 0;
    };

    struct image {
        std::vector<std::byte> bytes;
        std::uint64_t          entry = 0;
        std::uint64_t          stop  = 0; ///< 停表点：_stop 符号（自写程序约定），
                                         ///< 没有时退回 riscv-tests 的 test_end，再没有则为零
        std::vector<segment>   segs;
    };

    /// 装载失败的原因；字段描述现场，不存格式化文本
    struct load_fault {
        enum class kind : std::uint8_t {
            none,      ///< 成功
            open,      ///< 打不开文件
            format,    ///< 不是 ELF
            truncated, ///< 文件比头部声称的短
            no_stop,   ///< 要求停表符号但没有
            segment,   ///< 段写不进内存（越界等）
        };

        kind          state = kind::none;
        std::uint64_t at    = 0; ///< 出错位置：文件偏移或物理地址
    };

    /// 装载结果；img 仅在 err 状态为 none 时有效
    struct loaded {
        image      img;
        load_fault err;
    };

    /// 解析细节：外部只需要 load_vm，位段读取与表遍历收进深层命名空间
    namespace detail {

        template <class T>
        T le(const std::vector<std::byte>& b, std::size_t off, load_fault& err) {
            if (off + sizeof(T) > b.size()) {
                err = {load_fault::kind::truncated, off};
                return T{};
            }
            T v;
            std::memcpy(&v, b.data() + off, sizeof v);
            return v;
        }

        inline loaded parse(const std::string& path, bool require_stop) {
            loaded out{};
            std::ifstream f{path, std::ios::binary};
            if (!f) {
                out.err = {load_fault::kind::open, 0};
                return out;
            }
            f.seekg(0, std::ios::end);
            const std::streamoff size = f.tellg();
            if (size < 64) {
                out.err = {load_fault::kind::format, 0};
                return out;
            }
            f.seekg(0, std::ios::beg);
            out.img.bytes.resize(static_cast<std::size_t>(size));
            f.read(reinterpret_cast<char*>(out.img.bytes.data()), size);
            if (f.gcount() != size ||
                std::memcmp(out.img.bytes.data(), "\x7f""ELF", 4) != 0) {
                out.err = {load_fault::kind::format, 0};
                return out;
            }

            const auto&   b = out.img.bytes;
            const bool    is64 = static_cast<unsigned char>(b[4]) == 2;
            constexpr int kPtLoad = 1, kSymtab = 2;
            auto&         err = out.err;
            const auto    le64 = [&](std::size_t o) {
                return le<std::uint64_t>(b, o, err);
            };
            const auto le32 = [&](std::size_t o) {
                return le<std::uint32_t>(b, o, err);
            };
            const auto le16 = [&](std::size_t o) {
                return le<std::uint16_t>(b, o, err);
            };
            const auto at = [&](std::size_t o) { return is64 ? le64(o) : le32(o); };

            out.img.entry = at(24);
            const std::uint64_t phoff     = at(is64 ? 32 : 28);
            const std::uint64_t shoff     = at(is64 ? 40 : 32);
            const std::uint16_t phentsize = le16(is64 ? 54 : 42);
            const std::uint16_t phnum     = le16(is64 ? 56 : 44);
            const std::uint16_t shentsize = le16(is64 ? 58 : 46);
            const std::uint16_t shnum     = le16(is64 ? 60 : 48);
            if (err.state != load_fault::kind::none)
                return out;

            for (std::uint16_t i = 0; i < phnum; ++i) {
                const std::size_t o = static_cast<std::size_t>(phoff) +
                                      static_cast<std::size_t>(i) * phentsize;
                if (le32(o) != kPtLoad)
                    continue;
                segment s{};
                s.offset = at(o + (is64 ? 8 : 4));
                s.addr   = at(o + (is64 ? 24 : 12)); // p_paddr
                s.filesz = at(o + (is64 ? 32 : 16));
                out.img.segs.push_back(s);
            }

            for (std::uint16_t i = 0; i < shnum; ++i) {
                const std::size_t o = static_cast<std::size_t>(shoff) +
                                      static_cast<std::size_t>(i) * shentsize;
                if (le32(o + 4) != kSymtab)
                    continue;
                const std::size_t sym_off  = static_cast<std::size_t>(at(o + (is64 ? 24 : 16)));
                const std::size_t sym_size = static_cast<std::size_t>(at(o + (is64 ? 32 : 20)));
                const std::size_t str_sh   = le32(o + (is64 ? 40 : 24));
                const std::size_t so       = static_cast<std::size_t>(shoff) + str_sh * shentsize;
                const std::size_t str_off  = static_cast<std::size_t>(at(so + (is64 ? 24 : 16)));

                const std::size_t ent = is64 ? 24 : 16;
                for (std::size_t p = sym_off; p + ent <= sym_off + sym_size; p += ent) {
                    const std::size_t name = le32(p);
                    const std::size_t slot = str_off + name;
                    if (slot + 5 > b.size()) {
                        err = {load_fault::kind::truncated, slot};
                        return out;
                    }
                    const auto* cs = reinterpret_cast<const char*>(b.data() + slot);
                    if (std::memcmp(cs, "_stop", 5) == 0)
                        out.img.stop = at(p + (is64 ? 8 : 4));
                    else if (std::memcmp(cs, "test_end", 8) == 0 && out.img.stop == 0)
                        out.img.stop = at(p + (is64 ? 8 : 4));
                    else
                        continue;
                    break;
                }
                break;
            }
            if (err.state != load_fault::kind::none)
                return out;
            if (out.img.stop == 0 && require_stop)
                err = {load_fault::kind::no_stop, 0};
            return out;
        }

    } // namespace detail

    /// 把 ELF 装进一台虚拟机：段经宿主物理写，pc 指到入口。
    /// require_stop 为假时缺停表符号不算失败——固件与内核没有它。
    /// 返回镜像（含入口与停表点）供宿主安排停表条件；失败时 img 不可信
    template <class... Ext>
    loaded load_vm(vm<Ext...>& m, const std::string& path, bool require_stop = true) {
        loaded r = detail::parse(path, require_stop);
        if (r.err.state != load_fault::kind::none)
            return r;
        for (const segment& s : r.img.segs) {
            if (s.filesz == 0)
                continue;
            if (s.offset + s.filesz > r.img.bytes.size()) {
                r.err = {load_fault::kind::truncated, s.offset};
                return r;
            }
            if (m.mem().write(s.addr, r.img.bytes.data() + s.offset, s.filesz)) {
                r.err = {load_fault::kind::segment, s.addr};
                return r;
            }
        }
        m.regs().pc = static_cast<decltype(m.regs().pc)>(r.img.entry);
        return r;
    }

    /// 把裸二进制（如 U-Boot、内核 Image）整体摆到物理地址 base，
    /// 不动 pc——由固件按约定地址接手。entry 记录 base 供调用者核对
    template <class... Ext>
    loaded load_flat(vm<Ext...>& m, const std::string& path, std::uint64_t base) {
        loaded r;
        std::ifstream f{path, std::ios::binary};
        if (!f) {
            r.err = {load_fault::kind::open, 0};
            return r;
        }
        f.seekg(0, std::ios::end);
        const std::streamoff size = f.tellg();
        f.seekg(0);
        r.img.bytes.resize(static_cast<std::size_t>(size));
        f.read(reinterpret_cast<char*>(r.img.bytes.data()), size);
        if (!f) {
            r.err = {load_fault::kind::truncated, 0};
            return r;
        }
        if (m.mem().write(base, r.img.bytes.data(), r.img.bytes.size())) {
            r.err = {load_fault::kind::segment, base};
            return r;
        }
        r.img.segs.push_back({base, 0, r.img.bytes.size()});
        r.img.entry = base;
        return r;
    }

} // namespace cvm2::load
