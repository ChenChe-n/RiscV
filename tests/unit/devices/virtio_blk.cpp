// File-backed virtio-blk request tests, including short and multi-buffer chains.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {

    using cvm2test::check;
    using cvm2test::check_eq;

    namespace isa = cvm2::isa;
    using blk_t   = cvm2::virtio_blk;
    using vm_t    = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::vio_virtio_blk>;

    constexpr std::uint64_t kMemLimit = 0x8000'0000ull + (1ull << 22);
    constexpr std::uint64_t kDesc     = 0x8001'0000;
    constexpr std::uint64_t kAvail    = 0x8001'1000;
    constexpr std::uint64_t kUsed     = 0x8001'2000;
    constexpr std::uint64_t kHeader   = 0x8001'3000;
    constexpr std::uint64_t kStatus   = 0x8001'3100;
    constexpr std::uint64_t kData1    = 0x8002'0000;
    constexpr std::uint64_t kData2    = 0x8002'2000;
    constexpr std::uint16_t kQueueNum = 8;
    constexpr std::uint64_t kDiskSectors = 16;

    struct data_desc {
        std::uint64_t addr;
        std::uint32_t len;
    };

    struct request_result {
        std::uint8_t status;
        std::uint32_t used_len;
    };

    struct fixture {
        std::unique_ptr<vm_t> owner = std::make_unique<vm_t>(kMemLimit);
        vm_t& m = *owner;
        blk_t& blk = m.io().template get<isa::vio_virtio_blk>();
        std::string path;
        std::uint16_t avail_idx = 0;

        explicit fixture(const char* suffix) {
            std::filesystem::create_directories(CVM_TEST_OUTPUT_DIR);
            path = std::string(CVM_TEST_OUTPUT_DIR) + "/virtio-blk-" + suffix + ".img";
            {
                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                check(static_cast<bool>(file), "file-backed disk should be created");
                for (std::size_t i = 0; i < kDiskSectors * blk_t::sector_size; ++i) {
                    const auto b = static_cast<unsigned char>((i * 13u + 7u) & 0xffu);
                    file.put(static_cast<char>(b));
                }
                check(static_cast<bool>(file), "file-backed disk should be initialized");
            }
            check(blk.attach_file(path), "file-backed disk should attach");
            check_eq(blk.sectors(), kDiskSectors, "attached disk sector count");

            wr(blk_t::reg_status, blk_t::st_acknowledge);
            wr(blk_t::reg_status, blk_t::st_acknowledge | blk_t::st_driver);
            wr(blk_t::reg_driver_features_sel, 1);
            wr(blk_t::reg_driver_features, 1); // VERSION_1
            wr(blk_t::reg_status, blk_t::st_acknowledge | blk_t::st_driver |
                                      blk_t::st_features_ok);
            wr(blk_t::reg_status, blk_t::st_acknowledge | blk_t::st_driver |
                                      blk_t::st_features_ok | blk_t::st_driver_ok);

            wr(blk_t::reg_queue_num, kQueueNum);
            wr64(blk_t::reg_queue_desc_low, kDesc);
            wr64(blk_t::reg_queue_avail_low, kAvail);
            wr64(blk_t::reg_queue_used_low, kUsed);
            wr(blk_t::reg_queue_ready, 1);
            put16(kAvail + 2, 0);
            put16(kUsed + 2, 0);
        }

        void wr(std::uint32_t off, std::uint32_t value) {
            check(!m.mem().template store<std::uint32_t>(blk_t::base_addr + off, value),
                  "virtio-blk register write should succeed");
        }

        void wr64(std::uint32_t off, std::uint64_t value) {
            wr(off, static_cast<std::uint32_t>(value));
            wr(off + 4, static_cast<std::uint32_t>(value >> 32));
        }

        void put16(std::uint64_t addr, std::uint16_t value) {
            check(!m.mem().write(addr, &value, sizeof value), "guest memory write should succeed");
        }

        void put(std::uint64_t addr, const void* data, std::size_t len) {
            check(!m.mem().write(addr, data, len), "guest DMA input write should succeed");
        }

        void get(std::uint64_t addr, void* data, std::size_t len) {
            check(!m.mem().read(addr, data, len), "guest DMA output read should succeed");
        }

        void set_desc(unsigned index, std::uint64_t addr, std::uint32_t len,
                      std::uint16_t flags, std::uint16_t next) {
            std::byte raw[16]{};
            std::memcpy(raw, &addr, 8);
            std::memcpy(raw + 8, &len, 4);
            std::memcpy(raw + 12, &flags, 2);
            std::memcpy(raw + 14, &next, 2);
            check(!m.mem().write(kDesc + 16ull * index, raw, sizeof raw),
                  "descriptor write should succeed");
        }

        request_result request(std::uint32_t type, std::uint64_t sector,
                               const std::vector<data_desc>& data) {
            std::byte header[16]{};
            std::memcpy(header, &type, sizeof type);
            std::memcpy(header + 8, &sector, sizeof sector);
            put(kHeader, header, sizeof header);

            const unsigned count = static_cast<unsigned>(data.size());
            set_desc(0, kHeader, sizeof header, blk_t::d_next, 1);
            for (unsigned i = 0; i < count; ++i) {
                const bool device_writes = type == blk_t::t_in;
                const auto flags = static_cast<std::uint16_t>(
                    (device_writes ? blk_t::d_write : 0) | blk_t::d_next);
                set_desc(i + 1, data[i].addr, data[i].len, flags,
                         static_cast<std::uint16_t>(i + 2));
            }
            const unsigned status_index = count + 1;
            set_desc(status_index, kStatus, 1, blk_t::d_write, 0);
            const std::uint8_t bad_status = 0xff;
            put(kStatus, &bad_status, 1);

            put16(kAvail + 4 + 2ull * (avail_idx % kQueueNum), 0);
            ++avail_idx;
            put16(kAvail + 2, avail_idx);
            wr(blk_t::reg_queue_notify, 0);

            std::uint8_t status = 0xff;
            get(kStatus, &status, 1);
            std::uint16_t used_idx = 0;
            get(kUsed + 2, &used_idx, sizeof used_idx);
            check_eq(used_idx, avail_idx, "one request should add one used entry");
            std::uint32_t used_len = 0;
            get(kUsed + 4 + 8ull * ((used_idx - 1) % kQueueNum) + 4,
                &used_len, sizeof used_len);
            return {status, used_len};
        }

        static unsigned disk_byte(std::size_t offset) {
            return static_cast<unsigned>((offset * 13u + 7u) & 0xffu);
        }
    };

} // namespace

CVMT_CASE(file_backed_read_multi_descriptor) {
    fixture f{"read-multi"};
    constexpr std::uint32_t first = 1536;
    constexpr std::uint32_t second = 2560;
    std::array<std::byte, 2048> a;
    std::array<std::byte, 3072> b;
    a.fill(std::byte{0xa5});
    b.fill(std::byte{0xa5});
    f.put(kData1, a.data(), a.size());
    f.put(kData2, b.data(), b.size());

    const auto result = f.request(blk_t::t_in, 1, {{kData1, first}, {kData2, second}});
    check_eq(result.status, blk_t::s_ok, "multi-descriptor file read should succeed");
    check_eq(result.used_len, first + second, "read used length should be transferred bytes");
    f.get(kData1, a.data(), a.size());
    f.get(kData2, b.data(), b.size());
    for (std::size_t i = 0; i < first; ++i)
        check_eq(std::to_integer<unsigned>(a[i]), fixture::disk_byte(blk_t::sector_size + i),
                 "first read descriptor contents");
    for (std::size_t i = first; i < a.size(); ++i)
        check_eq(std::to_integer<unsigned>(a[i]), 0xa5u, "read must not write past count");
    for (std::size_t i = 0; i < second; ++i)
        check_eq(std::to_integer<unsigned>(b[i]),
                 fixture::disk_byte(blk_t::sector_size + first + i),
                 "second read descriptor contents");
    for (std::size_t i = second; i < b.size(); ++i)
        check_eq(std::to_integer<unsigned>(b[i]), 0xa5u, "read must not write past count");
}

CVMT_CASE(file_backed_write_multi_descriptor) {
    fixture f{"write-multi"};
    constexpr std::uint32_t first = 1024;
    constexpr std::uint32_t second = 3072;
    std::array<std::byte, first + second> payload{};
    for (std::size_t i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::byte>((i * 5u + 0x31u) & 0xffu);
    f.put(kData1, payload.data(), first);
    f.put(kData2, payload.data() + first, second);

    const auto result = f.request(blk_t::t_out, 4, {{kData1, first}, {kData2, second}});
    check_eq(result.status, blk_t::s_ok, "multi-descriptor file write should succeed");
    check_eq(f.request(blk_t::t_flush, 0, {}).status, blk_t::s_ok,
             "flush should succeed after file-backed writes");

    std::ifstream file(f.path, std::ios::binary);
    check(static_cast<bool>(file), "written disk file should reopen");
    file.seekg(static_cast<std::streamoff>(4 * blk_t::sector_size));
    std::array<std::byte, first + second> persisted{};
    file.read(reinterpret_cast<char*>(persisted.data()), persisted.size());
    check_eq(static_cast<std::size_t>(file.gcount()), persisted.size(),
             "written file range should be complete");
    for (std::size_t i = 0; i < persisted.size(); ++i)
        check_eq(std::to_integer<unsigned>(persisted[i]),
                 std::to_integer<unsigned>(payload[i]), "persisted descriptor contents");
}

CVMT_CASE(file_backed_small_and_zero_length) {
    fixture f{"small-zero"};
    std::array<std::byte, 64> data;
    data.fill(std::byte{0xa5});
    f.put(kData1, data.data(), data.size());

    const auto small = f.request(blk_t::t_in, 0, {{kData1, 37}});
    check_eq(small.status, blk_t::s_ok, "small file read should succeed");
    check_eq(small.used_len, 37u, "small read should report exact transferred length");
    f.get(kData1, data.data(), data.size());
    for (std::size_t i = 0; i < 37; ++i)
        check_eq(std::to_integer<unsigned>(data[i]), fixture::disk_byte(i),
                 "small read contents");
    for (std::size_t i = 37; i < data.size(); ++i)
        check_eq(std::to_integer<unsigned>(data[i]), 0xa5u, "small read tail remains unchanged");

    constexpr std::size_t write_len = 19;
    for (std::size_t i = 0; i < write_len; ++i)
        data[i] = static_cast<std::byte>(0xe0u + i);
    f.put(kData1, data.data(), data.size());
    check_eq(f.request(blk_t::t_out, 2, {{kData1, write_len}}).status, blk_t::s_ok,
             "short file-backed write should succeed");
    check_eq(f.request(blk_t::t_flush, 0, {}).status, blk_t::s_ok,
             "flush should succeed after short file-backed write");
    std::ifstream file(f.path, std::ios::binary);
    check(static_cast<bool>(file), "disk file should reopen after short write");
    file.seekg(static_cast<std::streamoff>(2 * blk_t::sector_size));
    std::array<std::byte, 64> persisted{};
    file.read(reinterpret_cast<char*>(persisted.data()), persisted.size());
    check_eq(static_cast<std::size_t>(file.gcount()), persisted.size(),
             "short write range should be readable");
    for (std::size_t i = 0; i < write_len; ++i)
        check_eq(std::to_integer<unsigned>(persisted[i]), 0xe0u + i,
                 "short write contents");
    for (std::size_t i = write_len; i < persisted.size(); ++i)
        check_eq(std::to_integer<unsigned>(persisted[i]), fixture::disk_byte(2 * 512 + i),
                 "short write must not overwrite bytes past count");

    const auto zero_read = f.request(blk_t::t_in, kDiskSectors, {{kData1, 0}});
    check_eq(zero_read.status, blk_t::s_ok, "zero-length read at disk end should succeed");
    check_eq(zero_read.used_len, 0u, "zero-length read should report zero bytes");
    const auto zero_write = f.request(blk_t::t_out, kDiskSectors, {{kData1, 0}});
    check_eq(zero_write.status, blk_t::s_ok, "zero-length write at disk end should succeed");
}

CVMT_CASE(file_backed_failure_status_propagation) {
    fixture f{"failure"};
    const auto range = f.request(blk_t::t_in, kDiskSectors, {{kData1, 1}});
    check_eq(range.status, blk_t::s_ioerr, "out-of-range read should report IOERR");

    constexpr std::uint64_t invalid_dma = 0x9000'0000;
    const auto read_dma = f.request(blk_t::t_in, 0, {{invalid_dma, 16}});
    check_eq(read_dma.status, blk_t::s_ioerr, "failed DMA output should report IOERR");
    const auto write_dma = f.request(blk_t::t_out, 0, {{invalid_dma, 16}});
    check_eq(write_dma.status, blk_t::s_ioerr, "failed DMA input should report IOERR");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
