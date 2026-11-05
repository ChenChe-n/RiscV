#pragma once

/// 裸机 ELF 的解析与装载：拷 PT_LOAD 段、找 _stop 停表点。
/// 目标位宽由 ELF 头自己决定（is64 分支在内部），宿主不预设、不重复判断。
/// 装载走宿主物理写——不翻译、不过保护，那不是测试要观察的东西。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace tools {

    struct segment {
        std::uint64_t addr   = 0;
        std::uint64_t offset = 0;
        std::uint64_t filesz = 0;
    };

    struct image {
        std::vector<std::byte> bytes;
        std::uint64_t          entry = 0;
        std::uint64_t          stop  = 0; ///< _stop 符号：停表点，客户机结束后自旋于此
        std::vector<segment>   segs;
    };

    template <class T>
    T le(const std::vector<std::byte>& b, std::size_t off) {
        if (off + sizeof(T) > b.size())
            throw std::runtime_error("ELF 越界读取");
        T v;
        std::memcpy(&v, b.data() + off, sizeof(T));
        return v;
    }

    inline image load_elf(const std::string& path) {
        std::ifstream f{path, std::ios::binary};
        if (!f)
            throw std::runtime_error("打不开 " + path);

        image img;
        const auto size = std::filesystem::file_size(path);
        img.bytes.resize(static_cast<std::size_t>(size));
        f.read(reinterpret_cast<char*>(img.bytes.data()), static_cast<std::streamsize>(size));
        if (img.bytes.size() < 64 || std::memcmp(img.bytes.data(), "\x7f""ELF", 4) != 0)
            throw std::runtime_error("不是 ELF: " + path);

        const auto&    b      = img.bytes;
        const bool     is64   = static_cast<unsigned char>(b[4]) == 2;
        constexpr int  kPtLoad = 1, kSymtab = 2;

        img.entry = is64 ? le<std::uint64_t>(b, 24) : le<std::uint32_t>(b, 24);

        const std::size_t   phoff     = is64 ? le<std::uint64_t>(b, 32) : le<std::uint32_t>(b, 28);
        const std::size_t   shoff     = is64 ? le<std::uint64_t>(b, 40) : le<std::uint32_t>(b, 32);
        const std::uint16_t phentsize = le<std::uint16_t>(b, is64 ? 54 : 42);
        const std::uint16_t phnum     = le<std::uint16_t>(b, is64 ? 56 : 44);
        const std::uint16_t shentsize = le<std::uint16_t>(b, is64 ? 58 : 46);
        const std::uint16_t shnum     = le<std::uint16_t>(b, is64 ? 60 : 48);

        for (std::uint16_t i = 0; i < phnum; ++i) {
            const std::size_t o = phoff + static_cast<std::size_t>(i) * phentsize;
            if (le<std::uint32_t>(b, o) != kPtLoad)
                continue;
            segment s{};
            if (is64) {
                s.offset = le<std::uint64_t>(b, o + 8);
                s.addr   = le<std::uint64_t>(b, o + 16);
                s.filesz = le<std::uint64_t>(b, o + 32);
            } else {
                s.offset = le<std::uint32_t>(b, o + 4);
                s.addr   = le<std::uint32_t>(b, o + 8);
                s.filesz = le<std::uint32_t>(b, o + 16);
            }
            img.segs.push_back(s);
        }

        for (std::uint16_t i = 0; i < shnum; ++i) {
            const std::size_t o = shoff + static_cast<std::size_t>(i) * shentsize;
            if (le<std::uint32_t>(b, o + 4) != kSymtab)
                continue;
            const std::size_t sym_off  = is64 ? le<std::uint64_t>(b, o + 24) : le<std::uint32_t>(b, o + 16);
            const std::size_t sym_size = is64 ? le<std::uint64_t>(b, o + 32) : le<std::uint32_t>(b, o + 20);
            const std::size_t str_sh   = le<std::uint32_t>(b, o + (is64 ? 40 : 24));
            const std::size_t so       = shoff + str_sh * shentsize;
            const std::size_t str_off  = is64 ? le<std::uint64_t>(b, so + 24) : le<std::uint32_t>(b, so + 16);

            const std::size_t ent = is64 ? 24 : 16;
            for (std::size_t p = sym_off; p + ent <= sym_off + sym_size; p += ent) {
                const std::size_t name = le<std::uint32_t>(b, p);
                const auto*       cs   = reinterpret_cast<const char*>(b.data() + str_off + name);
                if (std::strcmp(cs, "_stop") != 0)
                    continue;
                img.stop = is64 ? le<std::uint64_t>(b, p + 8) : le<std::uint32_t>(b, p + 4);
                break;
            }
            break;
        }
        if (img.stop == 0)
            throw std::runtime_error("符号表里没有 _stop: " + path);
        return img;
    }

    /// 把段写进客户机内存；Mem 提供 write(pa, buf, len)
    template <class Mem>
    void load_segments(Mem& mem, const image& img) {
        for (const auto& s : img.segs)
            if (auto e = mem.write(s.addr, img.bytes.data() + s.offset, s.filesz))
                throw std::runtime_error("加载段失败");
    }

} // namespace tools
