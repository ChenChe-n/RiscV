#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/machine/dtb.hpp"
#include "framework/framework.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;

    struct fdt_props {
        std::unordered_map<std::string, std::vector<std::byte>> props;

        static std::uint32_t be32(const std::byte* p) {
            return (std::uint32_t(std::to_integer<unsigned char>(p[0])) << 24) |
                   (std::uint32_t(std::to_integer<unsigned char>(p[1])) << 16) |
                   (std::uint32_t(std::to_integer<unsigned char>(p[2])) << 8) |
                   std::uint32_t(std::to_integer<unsigned char>(p[3]));
        }

        explicit fdt_props(const std::vector<std::byte>& blob) {
            const auto struct_off = be32(blob.data() + 8);
            const auto strings_off = be32(blob.data() + 12);
            const auto total = be32(blob.data() + 4);
            std::size_t off = struct_off;
            while (off + 4 <= total) {
                const auto token = be32(blob.data() + off);
                off += 4;
                if (token == 1) {
                    while (off < total && blob[off] != std::byte{}) ++off;
                    ++off;
                    off = (off + 3) & ~std::size_t(3);
                } else if (token == 2) {
                    continue;
                } else if (token == 3) {
                    const auto len = be32(blob.data() + off);
                    const auto nameoff = be32(blob.data() + off + 4);
                    off += 8;
                    const char* name = reinterpret_cast<const char*>(blob.data() + strings_off + nameoff);
                    props[std::string(name)] = {blob.begin() + off, blob.begin() + off + len};
                    off += len;
                    off = (off + 3) & ~std::size_t(3);
                } else if (token == 9) {
                    return;
                } else if (token != 4) {
                    throw std::runtime_error("bad FDT token");
                }
            }
            throw std::runtime_error("missing FDT_END");
        }

        std::string string(const char* key) const {
            auto it = props.find(key);
            if (it == props.end()) return {};
            return std::string(reinterpret_cast<const char*>(it->second.data()));
        }
        std::vector<std::string> stringlist(const char* key) const {
            std::vector<std::string> out;
            auto it = props.find(key);
            if (it == props.end()) return out;
            const auto& raw = it->second;
            for (std::size_t i = 0; i < raw.size();) {
                const char* s = reinterpret_cast<const char*>(raw.data() + i);
                const auto len = std::char_traits<char>::length(s);
                out.emplace_back(s, len);
                i += len + 1;
            }
            return out;
        }
        bool has(const char* key) const { return props.contains(key); }
        std::uint32_t u32(const char* key) const {
            const auto& raw = props.at(key);
            return be32(raw.data());
        }
    };

    template <class... Ext>
    fdt_props props_for() {
        cvm2::test_vm<Ext...> machine{0x1000};
        // dt::generate takes vm<Ext...>&: unwrap the JIT alias, pass the plain VM.
        if constexpr (cvm2::cvm_test_jit_enabled)
            return fdt_props{cvm2::dt::generate(machine.inner())};
        else
            return fdt_props{cvm2::dt::generate(machine)};
    }
}

CVMT_CASE(dtb_isa_exact_extensions_and_omissions) {
    const auto p = props_for<isa::rv64i, isa::m, isa::a, isa::f, isa::d, isa::c,
        isa::zicsr, isa::zifencei, isa::zicntr, isa::zihpm, isa::zba, isa::zbb,
        isa::zbs, isa::zicond, isa::zcb, isa::zcmop, isa::zimop, isa::zihintpause,
        isa::zihintntl, isa::zfa, isa::zfhmin, isa::zawrs, isa::zicbom, isa::zicbop,
        isa::zicboz, isa::zic64b, isa::ziccif, isa::ziccrse, isa::ziccamoa,
        isa::za64rs, isa::mode_s, isa::mode_u, isa::sv39, isa::v, isa::zkt,
        isa::zicclsm, isa::zvfhmin, isa::zvbb, isa::zvbc, isa::zvkt, isa::supm, isa::svpbmt,
        isa::smstateen, isa::sstc>();

    const std::vector<std::string> expected{
        "i", "m", "a", "f", "d", "c", "b", "v", "supm", "svade", "za64rs", "zawrs",
        "zba", "zbb", "zbs", "zcb", "zcmop", "zfa", "zfhmin", "zic64b",
        "zicbom", "zicbop", "zicboz", "ziccamoa", "ziccif", "zicclsm", "ziccrse",
        "zicntr", "zicond", "zicsr", "zifencei", "zihintntl", "zihintpause",
        "zihpm", "zimop", "zkt", "zvbb", "zvbc", "zvfhmin", "zvkt"};
    check(p.string("riscv,isa-base") == "rv64i", "isa-base exact RV64 base");
    const std::string expected_legacy =
        "rv64imafdcbv_supm_svade_za64rs_zawrs_zba_zbb_zbs_zcb_zcmop_zfa_zfhmin_zic64b_zicbom_zicbop_zicboz_ziccamoa_ziccif_zicclsm_ziccrse_zicond_zihintntl_zihintpause_zimop_zkt_zvbb_zvbc_zvfhmin_zvkt";
    check(p.string("riscv,isa") == expected_legacy,
          (std::string("legacy ISA format: ") + p.string("riscv,isa")).c_str());
    check(p.stringlist("riscv,isa-extensions") == expected,
          "modern ISA extension stringlist contains only supported registered names");
    const auto actual = p.stringlist("riscv,isa-extensions");
    for (const char* omitted : {"svpbmt", "smstateen",
                                "sstc", "za128rs", "s", "u"}) {
        check(std::find(actual.begin(), actual.end(), omitted) == actual.end(),
              std::string("extension omitted: ") + omitted);
        if (std::string(omitted).size() > 1)
            check(p.string("riscv,isa").find(std::string("_") + omitted) == std::string::npos,
                  std::string("legacy extension omitted: ") + omitted);
    }
}

CVMT_CASE(dtb_rva23_mandatory_extensions_are_advertised_only_when_enabled) {
    const auto none = props_for<isa::rv64i>();
    const auto zkt = props_for<isa::rv64i, isa::zkt>();
    const auto zvkt = props_for<isa::rv64i, isa::v, isa::zvkt>();
    const auto supm = props_for<isa::rv64i, isa::zicsr, isa::mode_u, isa::supm>();

    const auto reports = [](const fdt_props& p, const char* name) {
        const auto extensions = p.stringlist("riscv,isa-extensions");
        return std::find(extensions.begin(), extensions.end(), name) != extensions.end() &&
               p.string("riscv,isa").find(std::string("_") + name) != std::string::npos;
    };
    check(!reports(none, "zkt") && !reports(none, "zvkt") && !reports(none, "supm"),
          "mandatory profile extensions are absent when their tags are disabled");
    check(reports(zkt, "zkt") && !reports(zkt, "zvkt") && !reports(zkt, "supm"),
          "Zkt advertisement follows only the Zkt tag");
    check(reports(zvkt, "zvkt") && !reports(zvkt, "zkt") && !reports(zvkt, "supm"),
          "Zvkt advertisement follows only the Zvkt tag");
    check(reports(supm, "supm") && !reports(supm, "zkt") && !reports(supm, "zvkt"),
          "Supm advertisement follows only the Supm tag");
}

CVMT_CASE(dtb_legacy_i_implies_counter_csr_and_fence_extensions) {
    const auto p = props_for<isa::rv64i, isa::zicntr, isa::zicsr,
                             isa::zifencei, isa::zihpm>();
    check(p.string("riscv,isa") == "rv64i",
          "legacy ISA keeps i without redundantly spelling its implied extensions");
    check(p.stringlist("riscv,isa-extensions") ==
              std::vector<std::string>{"i", "zicntr", "zicsr", "zifencei", "zihpm"},
          "modern ISA extension list reports each implemented implied extension explicitly");
}
CVMT_CASE(dtb_zicclsm_is_reported_only_when_enabled) {
    const auto without = props_for<isa::rv64i>();
    const auto with = props_for<isa::rv64i, isa::zicclsm>();
    const auto without_extensions = without.stringlist("riscv,isa-extensions");
    const auto with_extensions = with.stringlist("riscv,isa-extensions");
    check(std::find(without_extensions.begin(), without_extensions.end(), "zicclsm") ==
              without_extensions.end() && without.string("riscv,isa").find("_zicclsm") ==
              std::string::npos,
          "DTB does not claim Zicclsm when the tag is absent");
    check(std::find(with_extensions.begin(), with_extensions.end(), "zicclsm") !=
              with_extensions.end() && with.string("riscv,isa").find("_zicclsm") !=
              std::string::npos,
          "DTB reports Zicclsm in modern and legacy ISA properties when enabled");
}
CVMT_CASE(dtb_v_is_reported_only_when_enabled) {
    const auto without = props_for<isa::rv64i>();
    const auto with = props_for<isa::rv64i, isa::v>();
    const auto without_extensions = without.stringlist("riscv,isa-extensions");
    const auto with_extensions = with.stringlist("riscv,isa-extensions");

    check(without.string("riscv,isa") == "rv64i" &&
              without_extensions == std::vector<std::string>{"i"},
          "DTB omits V when the vector tag is absent");
    check(with.string("riscv,isa") == "rv64iv" &&
              with_extensions == std::vector<std::string>{"i", "v"},
          "DTB reports V in legacy and modern ISA properties when enabled");
}
CVMT_CASE(dtb_vector_subextensions_are_reported_only_when_enabled) {
    const auto base = props_for<isa::rv64i, isa::v>();
    const auto zvbb = props_for<isa::rv64i, isa::v, isa::zvbb>();
    const auto zvbc = props_for<isa::rv64i, isa::v, isa::zvbc>();
    const auto zvfhmin = props_for<isa::rv64i, isa::f, isa::v, isa::zvfhmin>();

    const auto base_extensions = base.stringlist("riscv,isa-extensions");
    check(base_extensions == std::vector<std::string>{"i", "v"} &&
              base.string("riscv,isa") == "rv64iv",
          "DTB lists only I and V when no vector subextension tag is enabled");

    const auto check_enabled = [](const fdt_props& p, const char* name,
                                  const std::vector<std::string>& expected,
                                  const char* expected_legacy) {
        check(p.stringlist("riscv,isa-extensions") == expected,
              std::string("DTB modern list reports enabled ") + name);
        check(p.string("riscv,isa") == expected_legacy,
              std::string("DTB legacy ISA reports enabled ") + name);
    };
    check_enabled(zvbb, "zvbb", {"i", "v", "zvbb"}, "rv64iv_zvbb");
    check_enabled(zvbc, "zvbc", {"i", "v", "zvbc"}, "rv64iv_zvbc");
    check_enabled(zvfhmin, "zvfhmin", {"i", "f", "v", "zvfhmin"},
                  "rv64ifv_zvfhmin");
}

CVMT_CASE(dtb_bitmanip_b_requires_all_three_subextensions) {
    const auto zba_only = props_for<isa::rv64i, isa::zba>();
    const auto full_b = props_for<isa::rv64i, isa::zba, isa::zbb, isa::zbs>();
    const auto partial = zba_only.stringlist("riscv,isa-extensions");
    const auto complete = full_b.stringlist("riscv,isa-extensions");
    check(std::find(partial.begin(), partial.end(), "b") == partial.end(),
          "partial bitmanip subsets do not claim composite B");
    check(std::find(complete.begin(), complete.end(), "b") != complete.end(),
          "Zba+Zbb+Zbs report composite B");
}

CVMT_CASE(dtb_cbo_block_sizes_follow_each_extension) {
    const auto none = props_for<isa::rv64i>();
    const auto bom = props_for<isa::rv64i, isa::zicbom>();
    const auto bop = props_for<isa::rv64i, isa::zicbop>();
    const auto boz = props_for<isa::rv64i, isa::zicboz>();
    const auto all = props_for<isa::rv64i, isa::zicbom, isa::zicbop, isa::zicboz>();

    check(!none.has("riscv,cbom-block-size") && !none.has("riscv,cbop-block-size") &&
              !none.has("riscv,cboz-block-size"), "no CBO sizes without CBO extensions");
    check(bom.has("riscv,cbom-block-size") && bom.u32("riscv,cbom-block-size") == 64 &&
              !bom.has("riscv,cbop-block-size") && !bom.has("riscv,cboz-block-size"),
          "Zicbom reports only 64-byte CBOM block size");
    check(bop.has("riscv,cbop-block-size") && bop.u32("riscv,cbop-block-size") == 64 &&
              !bop.has("riscv,cbom-block-size") && !bop.has("riscv,cboz-block-size"),
          "Zicbop reports only 64-byte CBOP block size");
    check(boz.has("riscv,cboz-block-size") && boz.u32("riscv,cboz-block-size") == 64 &&
              !boz.has("riscv,cbom-block-size") && !boz.has("riscv,cbop-block-size"),
          "Zicboz reports only 64-byte CBOZ block size");
    check(all.u32("riscv,cbom-block-size") == 64 && all.u32("riscv,cbop-block-size") == 64 &&
              all.u32("riscv,cboz-block-size") == 64, "all enabled CBO sizes are 64 bytes");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
