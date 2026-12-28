#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

#include "cvm2/core/port.hpp"
#include "cvm2/machine/machine.hpp"
#include "cvm2/jit/cache/code_cache.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/memory/va_table.hpp"
#include "cvm2/jit/memory/write_hook.hpp"

namespace cvm2::jit {

    /// JIT execution front end: owns one interpreter `vm`, one code cache and a
    /// JIT private VA->PA table, and turns `step()` calls into "run one block of
    /// translated instructions, or fall back to the interpreter for one step".
    ///
    /// Step accounting:
    ///   * `last_steps()`       = guest instructions retired by JIT code in the
    ///                            most recent `jit_step()` call. It is 0 when
    ///                            the call was a pure interpreter fallback, and
    ///                            does not include an interpreter fallback that
    ///                            was run for a faulting/untranslatable
    ///                            instruction at the end of a block.
    ///   * `last_total_steps()` = everything retired by the call, i.e. the JIT
    ///                            retirements plus the single interpreter
    ///                            fallback step (if one ran and completed).
    /// `debug::for_each_step` uses `last_total_steps()` for its budget so that
    /// a block is charged for all of the instructions it actually retired.
    ///
    /// `jit_step()` by itself executes at least one guest instruction: when a
    /// block exits early because a load/store could not be served by the JIT
    /// TLB (or violated alignment/page bounds), the offending instruction was
    /// *not* executed by JIT code, so this layer runs exactly one interpreter
    /// step for it. That prevents the next scheduler call from re-entering a
    /// block whose first instruction deterministically misses again.
    template <class Backend, class... Ext>
    class jit_vm {
    public:
        using vm_t = ::cvm2::vm<Ext...>;
        using cpu_t = typename vm_t::cpu_t;
        using regs_t = typename vm_t::regs_t;
        using memory_t = typename vm_t::memory_t;
        using vio_t = typename vm_t::vio_t;
        using debug_t = typename vm_t::debug_t;
        static constexpr bool windowed = vm_t::windowed;
        static constexpr bool is_rv64 = ::cvm2::isa::has<::cvm2::isa::rv64i, Ext...>;
        static constexpr bool has_a = ::cvm2::isa::has<::cvm2::isa::a, Ext...>;

        explicit jit_vm(std::uint64_t mem_size)
            : vm_(mem_size), allocator_(), cache_(allocator_),
              pc_slots_(pc_slot_count) {
            // Generated stores consult this byte array to decide whether they
            // may continue in-block. Reserve entries for all guest RAM up front
            // so the pointer published into the run context stays valid.
            cache_.ensure_page_capacity(static_cast<std::size_t>((vm_.mem().size() >> 12) + 16));
            // Only writes through this VM's own memory instance may invalidate
            // this VM's translated blocks. Other VMs in the same process (e.g. a
            // reference interpreter next to a JIT VM) use different storage
            // subobjects and must not trigger spurious invalidations.
            hook_slot_ = register_write_hook_filtered(
                this, &jit_vm::write_hook_thunk, vm_.mem().jit_source_id());
            init_ctx();
        }
        ~jit_vm() {
            if (hook_slot_ >= 0)
                unregister_write_hook(hook_slot_);
        }
        jit_vm(const jit_vm&) = delete;
        jit_vm& operator=(const jit_vm&) = delete;
        /// `vm` is movable, and existing unit tests return a freshly built VM
        /// from helper functions by value. Move the guest state and TLB state,
        /// but start the moved-to VM with a fresh code cache (the cache owns
        /// blocks through its allocator, both of which stay with the source).
        /// The write hook is bound to `this` and to the memory storage
        /// subobject's address, so it must be re-registered on the new owner.
        jit_vm(jit_vm&& other)
            : vm_(std::move(other.vm_)), va_table_(std::move(other.va_table_)),
              allocator_(), cache_(allocator_), pc_slots_(pc_slot_count), hook_slot_(-1),
              jit_entries_(other.jit_entries_), jit_fallbacks_(other.jit_fallbacks_),
              tlb_mem_version_(other.tlb_mem_version_) {
            cache_.ensure_page_capacity(static_cast<std::size_t>((vm_.mem().size() >> 12) + 16));
            if (other.hook_slot_ >= 0) {
                unregister_write_hook(other.hook_slot_);
                other.hook_slot_ = -1;
            }
            hook_slot_ = register_write_hook_filtered(
                this, &jit_vm::write_hook_thunk, vm_.mem().jit_source_id());
            // vm_ and the VA table just moved: refresh every pointer/size that
            // generated code reads from the run context.
            init_ctx();
        }

        trap_ptr step() { return jit_step(); }

        /// Batch scheduler: keep executing cached JIT blocks from a tight C++
        /// loop without returning to the host's per-block loop each time.
        /// Branches and non-JIT instructions still execute via interpreter
        /// (jit_step fallback), and every block lookup goes through this
        /// generic scheduler loop (5A semantics preserved). step()/jit_step()
        /// remain unchanged for single-block/per-step callers.
        trap_ptr jit_run(std::uint64_t max_steps,
                         std::uint64_t stop_pc = std::numeric_limits<std::uint64_t>::max()) {
            std::uint64_t run_jit = 0, run_total = 0;
            last_steps_ = 0;
            last_total_steps_ = 0;
            if constexpr (!is_rv64) {
                auto t = jit_step();
                run_total = last_total_steps_;
                return t;
            } else {
                std::uint64_t pc = static_cast<std::uint64_t>(vm_.pc());
                while (run_total < max_steps) {
                    if (pc == stop_pc || vm_.waiting())
                        break;
                    const std::uint64_t mem_version = vm_.mem().jit_version();
                    if (mem_version != tlb_mem_version_) {
                        tlb_mem_version_ = mem_version;
                        va_table_.clear();
                        ctx_.tlb_version = mem_version;
                        last_jit_valid_ = false;
                        bump_code_epoch();
                    }
                    bool can_hot = true;
                    if constexpr (has_a) {
                        if (!vm_.mem().resv().idle()) can_hot = false;
                    }
                    const std::size_t slot_i = pc_slot_index(pc);
                    const auto& cached = pc_slots_[slot_i];
                    if (can_hot && cached.valid && !cached.negative && cached.pc == pc &&
                        cached.version == mem_version && cached.b != nullptr &&
                        cached.b->block_id == cached.b_id) {
                        const std::size_t host_off = cached.host_off;
                        const std::uint64_t pa_page_local = cached.pa_page;
                        // Copy tail metadata before running machine code; do not
                        // dereference `b` after generated code or C++ invalidation.
                        auto* b_ptr = cached.b;
                        const auto tail_off = b_ptr->tail_guest_offset;
                        const auto tail_len = b_ptr->tail_length;
                        const auto base_rx = reinterpret_cast<std::uint64_t>(b_ptr->code.rx);
                        auto fn = reinterpret_cast<void(*)(jit_run_context*)>(base_rx);
                        ctx_.va_page_base = pc & ~std::uint64_t{0xfff};
                        ctx_.exit_reason = exit_block_end;
                        ctx_.store_len = 0;
                        ctx_.entry_host = base_rx + host_off;
                        fn(&ctx_);
                        const std::uint64_t r = ctx_.retired;
                        const bool full_block = ctx_.exit_reason == exit_block_end;
                        pc = ctx_.guest_pc;
                        vm_.regs().pc = static_cast<decltype(vm_.regs().pc)>(pc);
                        run_jit += r;
                        run_total += r;
                        if (r != 0) {
                            if (full_block) {
                                last_retired_pc_ = ctx_.va_page_base + tail_off;
                                last_retired_pa_page_ = pa_page_local;
                                last_retired_pa_offset_ = tail_off;
                                last_retired_len_ = tail_len;
                                last_block_guest_end_ = tail_off;
                                last_jit_valid_ = true;
                            } else {
                                last_jit_valid_ = false;
                            }
                            if constexpr (::cvm2::detail::reg::has_counters<regs_t>::value) {
                                auto& ctr = vm_.regs().ctr;
                                if (!ctr.inhibit_pending) {
                                    if (!ctr.inhibited(0)) ctr.cycle += r;
                                    if (!ctr.inhibited(2)) ctr.instret += r;
                                } else {
                                    for (std::uint64_t i = 0; i < r; ++i) {
                                        ::cvm2::detail::reg::tick_cycle(vm_.regs());
                                        ::cvm2::detail::reg::tick_instret(vm_.regs());
                                    }
                                }
                            }
                            if constexpr (debug_t::has_steps) {
                                ++vm_.debug().steps.value.attempted;
                                vm_.debug().steps.value.retired += r;
                            }
                        }
                        ++jit_entries_;
                        if (!full_block || ctx_.store_len != 0) {
                            auto t = finish_block(pa_page_local, tail_off, tail_len, tail_off);
                            // finish_block overwrote last_total_steps_ with r + any fallback
                            run_total = run_total - r + last_total_steps_;
                            if (t) {
                                last_steps_ = run_jit;
                                last_total_steps_ = run_total;
                                return t;
                            }
                            pc = static_cast<std::uint64_t>(vm_.pc());
                            last_jit_valid_ = false;
                            if (r == 0 && last_total_steps_ == 0) {
                                // no progress guard
                                auto t2 = jit_step();
                                run_jit += last_steps_;
                                run_total += last_total_steps_;
                                if (t2) { last_steps_ = run_jit; last_total_steps_ = run_total; return t2; }
                            }
                            continue;
                        }
                        vm_.jit_block_sample_irqs();
                        const std::uint64_t after_irq = static_cast<std::uint64_t>(vm_.pc());
                        if (after_irq != pc) {
                            pc = after_irq;
                            last_jit_valid_ = false;
                        }
                        continue;
                    }
                    last_steps_ = 0;
                    last_total_steps_ = 0;
                    auto t = jit_step();
                    run_jit += last_steps_;
                    run_total += last_total_steps_;
                    pc = static_cast<std::uint64_t>(vm_.pc());
                    if (t) {
                        last_steps_ = run_jit;
                        last_total_steps_ = run_total;
                        return t;
                    }
                }
                last_steps_ = run_jit;
                last_total_steps_ = run_total;
                return nullptr;
            }
        }

        /// Hot block dispatch. Only the minimal per-entry work stays here: read
        /// the guest pc, validate its alignment, check the memory version, probe
        /// the private VA table and the direct-mapped block table, then run the
        /// block. Everything that can fetch, decode, translate, grow the cache or
        /// fall back lives in `jit_step_slow`.
        CVM_FORCE_INLINE trap_ptr jit_step() {
            const std::uint64_t pc0 = static_cast<std::uint64_t>(vm_.pc());
            // WFI has its own no-cycle wait/IRQ sampling semantics in step().
            if (vm_.waiting())
                return fallback(pc0);
            if constexpr (!is_rv64) {
                // RV32 (and any other non-RV64 configuration) always uses the
                // interpreter; keeping the class usable lets the test macro
                // switch instantiate it for every ISA configuration.
                return fallback(pc0);
            } else {
                // Compressed 16-bit instructions may sit at 2-byte alignment, so
                // only odd PCs are unaligned. A 32-bit instruction at offset 4094
                // would cross the page and is left to the interpreter.
                if ((pc0 & 1) != 0 || (pc0 & 0xfff) > 4094) [[unlikely]]
                    return fallback(pc0);

                // A mapping/permission/privilege change bumps mem().jit_version().
                // Entries carry the version they were resolved with, so old
                // entries miss in machine code; clearing here also bounds stale
                // direct-mapped entries and bumps the table's own generation.
                const std::uint64_t mem_version = vm_.mem().jit_version();
                if (mem_version != tlb_mem_version_) [[unlikely]] {
                    tlb_mem_version_ = mem_version;
                    va_table_.clear();
                    // Blocks built under the old mapping must not be extended:
                    // their physical pages may no longer correspond to this VA.
                    last_jit_valid_ = false;
                    // Generated load/store code compares the entries' version
                    // against this cached copy in the run context.
                    ctx_.tlb_version = mem_version;
                }

                // PC-keyed dispatch cache: a repeated entry pc resolves in one
                // slot check, skipping the VA-table probe and the block table
                // (and, for a branch/jump/CSR marker, the whole cache miss and
                // decode). Entries are valid only for the memory version and
                // code-removal epoch they were recorded under.
                pc_slot& cached = pc_slots_[pc_slot_index(pc0)];
                if (cached.valid && cached.pc == pc0 && cached.version == mem_version &&
                    (cached.negative ? (cached.epoch == code_epoch_)
                                     : (cached.b != nullptr && cached.b->block_id == cached.b_id))) {
                    if (!cached.negative)
                        return run_block(cached.b, cached.pa_page, cached.host_off, pc0);
                    std::uint64_t cached_pa = 0;
                    std::byte* cached_page = nullptr;
                    if (lookup_va(pc0, mem_version,
                                  static_cast<std::uint8_t>(va_table::execute),
                                  cached_pa, cached_page))
                        return fallback_fetched(pc0, read_instruction(cached_page, pc0));
                    return fallback(pc0);
                }

                const auto guest_off = static_cast<std::uint16_t>(pc0 & 0xfff);
                std::uint64_t pa_page = 0;
                std::byte* host_page = nullptr;

                // Fast path: the VA->PA page and its execute permission were
                // already proved for this memory version and a translated block
                // covers this exact guest offset. No jit_query_page, no
                // instruction fetch, no decode and no data-TLB refill.
                if (lookup_va(pc0, mem_version,
                              static_cast<std::uint8_t>(va_table::execute),
                              pa_page, host_page)) {
                    std::size_t host_off = 0;
                    if (block_t* b = cache_.find_fast(pa_page, guest_off, host_off)) {
                        remember_block_entry(pc0, mem_version, b, pa_page, host_off);
                        return run_block(b, pa_page, host_off, pc0);
                    }
                }
                // Pass along any successful execute-permission lookup so the
                // slow path does not re-probe the VA table for the same pc.
                return jit_step_slow(pc0, mem_version, pa_page, host_page);
            }
        }

        /// Cold path: a VA/code-cache miss, an untranslated block boundary, or a
        /// direct-mapped lookup miss. Kept out of line so the hot dispatch stays
        /// small and leaf-like.
        CVM_NOINLINE trap_ptr jit_step_slow(std::uint64_t pc0, std::uint64_t mem_version,
                                             std::uint64_t pa_page, std::byte* host_page) {
            // A valid TLB entry at this memory version is reused (the
            // interpreter TLB contract keeps stale translations until a fence
            // bumps the version); only a miss/version mismatch walks the page
            // tables.
            if (host_page == nullptr &&
                !resolve_code_page(pc0, mem_version, pa_page, host_page))
                return fallback(pc0);

            const auto guest_off = static_cast<std::uint16_t>(pc0 & 0xfff);
            // Read the instruction from the resolved host page. This is the
            // instruction-fetch equivalent of the interpreter's TLB hit path: a
            // valid cached translation never re-walks.
            const auto page_off = static_cast<std::size_t>(pc0 & 0xfff);
            std::uint16_t low = 0;
            std::memcpy(&low, host_page + page_off, sizeof(low));
            std::uint32_t raw = low;
            if ((raw & 3u) == 3u) {
                // A 32-bit instruction may only be translated when all four
                // bytes live in this page; the interpreter handles the rare
                // cross-page fetch.
                if ((pc0 & 0xfff) > 4092)
                    return fallback(pc0);
                std::uint32_t full = 0;
                std::memcpy(&full, host_page + page_off, sizeof(full));
                raw = full;
                // A 32-bit instruction whose major opcode is not one of the
                // integer ALU/upper/load/store families is never translated
                // (branches, jumps, CSRs, fences, atomics, ...). Skip the full
                // decode and hand it straight to the interpreter; the opcode
                // dispatch below cannot mark any other major opcode jit_able.
                switch (raw & 0x7fu) {
                case 0x13: case 0x17: case 0x1b: case 0x03:
                case 0x23: case 0x33: case 0x37: case 0x3b:
                    break;
                default:
                    remember_non_jit(pc0, mem_version);
                    return fallback_fetched(pc0, raw);
                }
            }
            // `decode_for` delegates to `decode` for base instructions and only
            // marks M/Zbb helper ops jit_able when those extensions are present
            // in this VM's configuration; guest VMs without them keep those ops
            // on the interpreter (illegal-instruction) path.
            const auto d = frontend::riscv::decode_for<Ext...>(raw);
            const bool is_mem = is_memory_instruction(d);
            if ((d.length != 2 && d.length != 4) || (!d.jit_able && !is_mem)) {
                remember_non_jit(pc0, mem_version);
                return fallback_fetched(pc0, raw);
            }
            // If we are about to enter directly at a load/store, resolve its
            // data page now so the very first execution can hit the JIT TLB.
            if (is_mem)
                (void)refill_data_tlb(d);

            std::size_t host_off = 0;
            block_t* b = cache_.find_fast(pa_page, guest_off, host_off);
            if (b == nullptr) {
                block_t* found = nullptr;
                const bool can_append = last_jit_valid_ &&
                    last_retired_pc_ + last_retired_len_ == pc0 &&
                    (last_retired_pc_ >> 12) == (pc0 >> 12) &&
                    last_retired_pa_page_ == pa_page &&
                    last_block_guest_end_ == last_retired_pa_offset_;
                if (can_append) {
                    std::size_t ignored_off = 0;
                    found = cache_.find_fast(pa_page, last_block_guest_end_, ignored_off);
                    if (found != nullptr &&
                        found->last_guest_offset() == last_block_guest_end_) {
                        if (!cache_.append(*found, guest_off, d,
                            offsetof(jit_run_context,va_page_base), offsetof(jit_run_context,guest_pc),
                            offsetof(jit_run_context,retired)))
                            return fallback(pc0);
                    } else {
                        found = nullptr;
                    }
                }
                if (found == nullptr) {
                    found = cache_.create(pa_page, guest_off, d,
                        offsetof(jit_run_context,va_page_base), offsetof(jit_run_context,guest_pc),
                        offsetof(jit_run_context,retired));
                    if (found == nullptr)
                        return fallback(pc0);
                }
                // append/create bumped the page generation; re-resolve through
                // find_fast to refresh the direct-mapped slot and pick up the
                // (possibly relocated) code slot's entry offset.
                b = cache_.find_fast(pa_page, guest_off, host_off);
                if (b == nullptr)
                    return fallback(pc0);
            }
            remember_block_entry(pc0, mem_version, b, pa_page, host_off);
            return run_block(b, pa_page, host_off, pc0);
        }

        regs_t& regs() noexcept { return vm_.regs(); }
        const regs_t& regs() const noexcept { return vm_.regs(); }
        /// The wrapped interpreter VM itself, for host APIs that specifically
        /// take `vm<Ext...>&` (loader, device-tree generation, ...).
        vm_t& inner() noexcept { return vm_; }
        const vm_t& inner() const noexcept { return vm_; }
        memory_t& mem() noexcept { return vm_.mem(); }
        const memory_t& mem() const noexcept { return vm_.mem(); }
        vio_t& io() noexcept { return vm_.io(); }
        debug_t& debug() noexcept { return vm_.debug(); }
        const debug_t& debug() const noexcept { return vm_.debug(); }
        std::uint64_t pc() const noexcept { return vm_.pc(); }
        bool waiting() const noexcept { return vm_.waiting(); }
        void wake() noexcept { vm_.wake(); }
        cpu_t& cpu() noexcept { return vm_.cpu(); }
        const cpu_t& cpu() const noexcept { return vm_.cpu(); }
        void reset() noexcept {
            vm_.reset();
            last_jit_valid_ = false;
            last_steps_ = 0;
            last_total_steps_ = 0;
            last_retired_pc_ = 0;
            last_retired_pa_page_ = 0;
            last_retired_pa_offset_ = 0;
            last_retired_len_ = 0;
            last_block_guest_end_ = 0;
            // A reset can switch translation context (satp/privilege). Drop the
            // JIT VA table explicitly so no old mapping survives; code blocks stay
            // valid across CPU reset because they depend only on guest memory.
            va_table_.clear();
            tlb_mem_version_ = 0;
            // The next entry either refreshes ctx_.tlb_version through the
            // version-change branch or (if the memory version is 0) already
            // matches the cleared table's entries.
            ctx_.tlb_version = 0;
            // Blocks survive a CPU reset, but cached VA->block entries do not:
            // a reset can switch the translation context.
            bump_code_epoch();
        }
        static constexpr auto window_layout() noexcept requires requires { memory_t::window_layout(); } {
            return memory_t::window_layout();
        }
        /// JIT-retired guest instructions of the most recent `jit_step()` call.
        std::uint64_t last_steps() const noexcept { return last_steps_; }
        /// Total guest instructions retired by the most recent `jit_step()` call
        /// (JIT retirements plus an interpreter fallback, when one completed).
        std::uint64_t last_total_steps() const noexcept { return last_total_steps_; }
        std::uint64_t blocks_created() const noexcept { return cache_.blocks_created(); }
        std::uint64_t instructions_translated() const noexcept { return cache_.instructions_translated(); }
        std::uint64_t jit_entries() const noexcept { return jit_entries_; }
        std::uint64_t jit_fallbacks() const noexcept { return jit_fallbacks_; }
        void invalidate_write(std::uint64_t pa, std::uint64_t len) {
            // The PC dispatch cache holds raw block pointers, so it must be
            // invalidated whenever a block can actually have been removed.
            if (cache_.invalidate_write(pa, len))
                bump_code_epoch();
            last_jit_valid_ = false;
        }

    private:
        using guest_op = frontend::riscv::guest_op;
        using block_t = typename code_cache<Backend>::block;

        /// One PC-keyed dispatch slot. `negative` marks an instruction that is
        /// never translated (branch/jump/CSR/illegal encoding); executing it via
        /// `fallback` is always semantically correct even if the code bytes later
        /// change, because the interpreter re-fetches and re-decodes the
        /// instruction. A positive entry is invalidated whenever a block is
        /// removed (epoch) or the memory version changes.
        struct pc_slot {
            std::uint64_t pc = 0;
            std::uint64_t version = 0;
            std::uint64_t epoch = 0;
            std::uint64_t pa_page = 0;
            block_t* b = nullptr;
            std::uint64_t b_id = 0;
            std::uint32_t host_off = 0;
            bool valid = false;
            bool negative = false;
        };
        static constexpr unsigned pc_slot_bits = 12;
        static constexpr std::size_t pc_slot_count = std::size_t{1} << pc_slot_bits;

        vm_t vm_;
        va_table va_table_;
        jit_code_allocator allocator_;
        code_cache<Backend> cache_;
        jit_run_context ctx_{};
        std::vector<pc_slot> pc_slots_;
        int hook_slot_ = -1;
        std::uint64_t last_steps_ = 0, last_total_steps_ = 0, jit_entries_ = 0, jit_fallbacks_ = 0;
        std::uint64_t last_retired_pc_ = 0, last_retired_pa_page_ = 0;
        std::uint16_t last_retired_pa_offset_ = 0, last_block_guest_end_ = 0;
        std::uint8_t last_retired_len_ = 0;
        std::uint64_t tlb_mem_version_ = 0;
        std::uint64_t code_epoch_ = 1;
        bool last_jit_valid_ = false;

        static std::size_t pc_slot_index(std::uint64_t pc) noexcept {
            return static_cast<std::size_t>(
                (pc * 0x9E3779B97F4A7C15ull) >> (64 - pc_slot_bits));
        }
        static_assert(pc_slot_count == (std::size_t{1} << pc_slot_bits));

        static std::uint32_t read_instruction(const std::byte* host_page,
                                              std::uint64_t pc0) noexcept {
            const auto off = static_cast<std::size_t>(pc0 & 0xfff);
            std::uint16_t low = 0;
            std::memcpy(&low, host_page + off, sizeof(low));
            if ((low & 3u) != 3u)
                return low;
            std::uint32_t full = 0;
            std::memcpy(&full, host_page + off, sizeof(full));
            return full;
        }

        void bump_code_epoch() noexcept {
            ++code_epoch_;
            if (code_epoch_ == 0) code_epoch_ = 1;
        }

        void remember_block_entry(std::uint64_t pc0, std::uint64_t mem_version,
                                  block_t* b, std::uint64_t pa_page,
                                  std::size_t host_off) noexcept {
            pc_slot& slot = pc_slots_[pc_slot_index(pc0)];
            slot.pc = pc0;
            slot.version = mem_version;
            slot.epoch = code_epoch_;
            slot.pa_page = pa_page;
            slot.b = b;
            slot.b_id = b->block_id;
            slot.host_off = static_cast<std::uint32_t>(host_off);
            slot.valid = true;
            slot.negative = false;
        }

        void remember_non_jit(std::uint64_t pc0, std::uint64_t mem_version) noexcept {
            pc_slot& slot = pc_slots_[pc_slot_index(pc0)];
            slot.pc = pc0;
            slot.version = mem_version;
            slot.epoch = code_epoch_;
            slot.pa_page = 0;
            slot.b = nullptr;
            slot.host_off = 0;
            slot.valid = true;
            slot.negative = true;
        }

        /// Publish the run-context fields that depend only on stable object
        /// addresses. Called once from each constructor (and therefore again
        /// after a move, when vm_ and the VA table have new addresses); the
        /// remaining fields are refreshed per block entry.
        void init_ctx() noexcept {
            // RV32 configurations always use the interpreter; the run-context
            // pointer width (uint64_t) only matches the RV64 register file.
            if constexpr (is_rv64) {
                ctx_.x = vm_.regs().x.x.data();
                ctx_.tlb = &va_table_;
                ctx_.tlb_entries = va_table_.data();
                ctx_.tlb_count = va_table_.size();
                ctx_.tlb_version = vm_.mem().jit_version();
                ctx_.page_code_flags = cache_.page_code_flags();
                ctx_.page_code_flag_count = cache_.page_code_flag_count();
            }
        }

        /// Equivalent to `va_table_.lookup(va, version, required, pa_page,
        /// &host_page)` (which requires a non-null host page). `va_table_` is
        /// always constructed with its default power-of-two entry count and is
        /// never resized, so indexing with the mask is identical to the
        /// table's runtime `vpn % size()` while avoiding a division per entry.
        CVM_FORCE_INLINE bool lookup_va(std::uint64_t va, std::uint64_t version,
                                        std::uint8_t required, std::uint64_t& pa_page,
                                        std::byte*& host_page) const noexcept {
            const auto vpn = va >> 12;
            const auto& e = va_table_.data()[static_cast<std::size_t>(vpn) & va_table_.mask()];
            if (!e.valid || e.vpn != vpn || e.version != version ||
                (e.permissions & required) != required || e.host_page == nullptr)
                return false;
            pa_page = e.ppn << 12;
            host_page = e.host_page;
            return true;
        }

        /// Enter `b` at `host_off` and account for its exit. Always inlined into
        /// the two dispatch sites so the block-entry setup lives in one place.
        CVM_FORCE_INLINE trap_ptr run_block(block_t* b, std::uint64_t pa_page,
                                            std::size_t host_off, std::uint64_t pc0) {
            // Copy everything the exit bookkeeping needs out of the block
            // BEFORE entering generated code. Nothing below may dereference
            // `b`: interpreter fallback, interrupt sampling and the store
            // invalidation path can all remove it from the cache.
            const std::uint16_t tail_guest_offset = b->tail_guest_offset;
            const std::uint8_t tail_length = b->tail_length;
            const std::uint16_t block_guest_end = tail_guest_offset;
            using fn_t = void(*)(jit_run_context*);
            auto fn = reinterpret_cast<fn_t>(b->code.rx);
            const auto entry_host =
                reinterpret_cast<std::uint64_t>(b->code.rx) + host_off;

            // Persistent run context: invariant pointers/array sizes were
            // published once by init_ctx(); only the fields generated code reads
            // and finish_block consumes are refreshed here. The generated
            // prologue sets ctx.retired to 0 and every exit path (exit stub or
            // inline exit) writes ctx.retired and ctx.guest_pc before returning,
            // so those two are not pre-cleared on entry.
            ctx_.va_page_base = pc0 & ~std::uint64_t{0xfff};
            ctx_.exit_reason = exit_block_end;
            ctx_.store_len = 0;
            ctx_.entry_host = entry_host;
            // An inline store may continue in the block without reporting
            // store_pa/store_len. That is only safe when it cannot bypass an
            // LR/SC reservation invalidation: with A enabled and a reservation
            // armed, keep the flags unpublished so stores take the
            // conservative exit_store_retired path (which calls note_store).
            // The page-presence array is reserved for all guest RAM during
            // setup and blocks can only exist on resident RAM pages, so its
            // pointer/count normally never change after init_ctx(). Refresh
            // them only if the published count is stale (cheap check, keeps the
            // safety of per-entry publication) or when an armed LR/SC
            // reservation forces the conservative store path.
            const auto flag_count = cache_.page_code_flag_count();
            if constexpr (has_a) {
                if (vm_.mem().resv().idle()) {
                    if (ctx_.page_code_flag_count != flag_count) {
                        ctx_.page_code_flags = cache_.page_code_flags();
                        ctx_.page_code_flag_count = flag_count;
                    }
                } else {
                    ctx_.page_code_flags = nullptr;
                    ctx_.page_code_flag_count = 0;
                }
            } else if (ctx_.page_code_flag_count != flag_count) {
                ctx_.page_code_flags = cache_.page_code_flags();
                ctx_.page_code_flag_count = flag_count;
            }

            // Linear block layout: [prologue_dispatch][I0]...[Ik][exit_stub].
            // Always enter at offset 0; the shared prologue loads
            // ctx.entry_host and jumps to the selected instruction body.
            fn(&ctx_);
            return finish_block(pa_page, tail_guest_offset, tail_length, block_guest_end);
        }

        static constexpr bool is_memory_instruction(
            const frontend::riscv::decoded_instruction& d) noexcept {
            // Compressed loads/stores (length 2) are translated too. The EA is
            // always x[d.rs1] + d.imm and the width is d.funct3, independent of
            // the instruction encoding length.
            return (d.length == 2 || d.length == 4) &&
                   (d.op == guest_op::load || d.op == guest_op::store);
        }

        /// Resolve the code page for `pc0` without re-walking page tables when the
        /// JIT VA table already holds a valid entry for this memory version.
        /// A cached entry without execute permission is a hit too: the interpreter
        /// TLB would fault on the stale PTE rather than see a newer one, so the
        /// caller hands the instruction to the interpreter. Returns false whenever
        /// the interpreter must run the instruction.
        bool resolve_code_page(std::uint64_t pc0, std::uint64_t mem_version,
                               std::uint64_t& pa_page, std::byte*& host_page) {
            std::byte* cached_host = nullptr;
            if (lookup_va(pc0, mem_version, 0, pa_page, cached_host)) {
                if (!lookup_va(pc0, mem_version,
                               static_cast<std::uint8_t>(va_table::execute),
                               pa_page, cached_host))
                    return false;
                host_page = cached_host;
                return true;
            }
            typename memory_t::jit_page_info page{};
            if (!vm_.mem().jit_query_page(pc0, page))
                return false;
            // Fetching must be allowed to execute; a present-but-non-exec code
            // page has to fault in the interpreter instead.
            if ((page.permissions & static_cast<std::uint8_t>(va_table::execute)) == 0)
                return false;
            va_table_.insert(pc0, page.pa_page, page.version, page.permissions,
                             page.host_page);
            pa_page = page.pa_page;
            host_page = page.host_page;
            return true;
        }

        /// Resolve the data page referenced by a decoded load/store using the
        /// current register state. `jit_query_page` already applies the
        /// authoritative translation, privilege and PMP checks and reports the
        /// individually allowed R/W/X bits, so a data-only page is accepted.
        bool refill_data_tlb(const frontend::riscv::decoded_instruction& d) {
            if (!is_memory_instruction(d))
                return false;
            const bool is_store = d.op == guest_op::store;
            const std::uint64_t ea =
                vm_.regs().x.x[d.rs1] + static_cast<std::uint64_t>(d.imm);
            const std::uint8_t need = static_cast<std::uint8_t>(
                is_store ? va_table::write : va_table::read);
            const std::uint64_t version = vm_.mem().jit_version();
            std::uint64_t cached_pa = 0;
            std::byte* cached_host = nullptr;
            // TLB first: a valid entry for this memory version is authoritative
            // until a fence/context change bumps the version. Re-walking the page
            // tables here would observe host PTE writes that the interpreter TLB
            // (correctly) does not see until sfence.vma. If the cached entry lacks
            // the required permission, keep it and let the interpreter handle the
            // access with its own stale translation.
            if (lookup_va(ea, version, 0, cached_pa, cached_host)) {
                return lookup_va(ea, version, need, cached_pa, cached_host);
            }
            typename memory_t::jit_page_info info{};
            if (!vm_.mem().jit_query_page(ea, info))
                return false;
            if ((info.permissions & need) != need)
                return false;
            va_table_.insert(ea, info.pa_page, info.version, info.permissions, info.host_page);
            return true;
        }

        /// Re-decode the instruction the JIT refused (it did not execute it) and
        /// refill its data TLB entry so the next JIT entry takes the fast path.
        void refill_faulting_memory_instruction(std::uint64_t va) {
            // The instruction was executed from a translated block, so its code
            // page is still cached at the current memory version. Read the word
            // from that cached host page instead of asking the memory facade to
            // translate it again: a code-fetch TLB hit must not walk page tables
            // (the interpreter TLB only refreshes after a fence/version bump).
            std::uint64_t pa_page = 0;
            std::byte* host_page = nullptr;
            if (!lookup_va(va, vm_.mem().jit_version(),
                           static_cast<std::uint8_t>(va_table::execute),
                           pa_page, host_page))
                return;
            const auto page_off = static_cast<std::size_t>(va & 0xfff);
            if (page_off > 4094)
                return; // odd PC: never a valid instruction start
            if (page_off > 4092) {
                // A compressed instruction may sit at offset 4094. A 32-bit
                // instruction there would cross the host page; leave that rare
                // fetch to the interpreter.
                std::uint16_t low = 0;
                std::memcpy(&low, host_page + page_off, sizeof(low));
                if ((low & 3u) == 3u)
                    return;
                const auto d = frontend::riscv::decode(std::uint32_t{low});
                if (is_memory_instruction(d))
                    (void)refill_data_tlb(d);
                return;
            }
            std::uint32_t raw = 0;
            std::memcpy(&raw, host_page + page_off, sizeof(raw));
            const auto d = frontend::riscv::decode(raw);
            if (is_memory_instruction(d))
                (void)refill_data_tlb(d);
        }

        std::uint64_t interpreter_retired() const noexcept {
            if constexpr (debug_t::has_steps)
                return vm_.debug().steps.value.retired;
            else
                return 0;
        }

        /// Interpreted steps reported by the last `vm_.step()`: exact when the
        /// debug step counters are compiled in, otherwise "one if it completed".
        std::uint64_t interpreter_step_count(std::uint64_t before, const trap_ptr& t) const noexcept {
            if constexpr (debug_t::has_steps) {
                return vm_.debug().steps.value.retired - before;
            } else {
                return t ? 0 : 1;
            }
        }

        static void write_hook_thunk(void* p, std::uint64_t pa, std::uint64_t len) noexcept {
            static_cast<jit_vm*>(p)->invalidate_write(pa, len);
        }

        /// Shared post-execution path for both the fast and slow block entry.
        /// `pa_page` and the tail metadata are passed by value: the block that
        /// was entered has already returned, and anything below may invalidate
        /// it, so it must not be dereferenced via the cache any more.
        trap_ptr finish_block(std::uint64_t pa_page,
                              std::uint16_t tail_guest_offset,
                              std::uint8_t tail_length,
                              std::uint16_t block_guest_end) {
            const std::uint64_t retired = ctx_.retired;
            const bool full_block = ctx_.exit_reason == exit_block_end;
            last_steps_ = retired;
            last_total_steps_ = retired;
            vm_.regs().pc = ctx_.guest_pc;

            if (retired != 0) {
                if (full_block) {
                    // A normal block exit retires the whole suffix from the entry
                    // point to the tail, so the last retired instruction is always
                    // the block's last instruction.
                    last_retired_pc_ = ctx_.va_page_base + tail_guest_offset;
                    last_retired_pa_page_ = pa_page;
                    last_retired_pa_offset_ = tail_guest_offset;
                    last_retired_len_ = tail_length;
                    last_block_guest_end_ = block_guest_end;
                    last_jit_valid_ = true;
                } else {
                    // store exit / TLB miss / access boundary: do not append to
                    // this block on the next call.
                    last_jit_valid_ = false;
                }
                if constexpr (::cvm2::detail::reg::has_counters<regs_t>::value) {
                    auto& ctr = vm_.regs().ctr;
                    // JIT-retired instructions cannot write CSRs, so a pending
                    // mcountinhibit update is not expected here. Keep the exact
                    // one-tick-at-a-time semantics for that rare case; otherwise
                    // tick_cycle/tick_instret reduce to one conditional add each
                    // (they do not check anything else that changes in a block).
                    if (!ctr.inhibit_pending) {
                        if (!ctr.inhibited(0))
                            ctr.cycle += retired;
                        if (!ctr.inhibited(2))
                            ctr.instret += retired;
                    } else {
                        for (std::uint64_t i = 0; i < retired; ++i) {
                            ::cvm2::detail::reg::tick_cycle(vm_.regs());
                            ::cvm2::detail::reg::tick_instret(vm_.regs());
                        }
                    }
                }
                if constexpr (debug_t::has_steps) {
                    ++vm_.debug().steps.value.attempted;
                    vm_.debug().steps.value.retired += retired;
                }
            }

            // Inline JIT stores bypass the memory facade, so their physical range
            // is reported back through the run context. Invalidate after the block
            // has left JIT code; a self-modifying store therefore removes this very
            // block before any host pointer is reused.
            if (ctx_.store_len != 0) {
                // Inline JIT stores bypass the memory facade and therefore its
                // LR/SC reservation watch. Run note_store unconditionally (also
                // when the write misses every block's code range) so an armed
                // reservation is invalidated exactly as for an interpreted store.
                if constexpr (has_a)
                    vm_.mem().resv().note_store(ctx_.store_pa, ctx_.store_len);
                invalidate_write(ctx_.store_pa, ctx_.store_len);
                last_jit_valid_ = false;
            }

            // Block-end interrupt sampling (privileged configurations only).
            // Delivery changes pc to the handler; the interpreter fallback below
            // must not then execute the old instruction at guest_pc.
            if (retired != 0) {
                vm_.jit_block_sample_irqs();
                if (static_cast<std::uint64_t>(vm_.pc()) != ctx_.guest_pc)
                    last_jit_valid_ = false;
            }

            ++jit_entries_;

            if (ctx_.exit_reason == exit_tlb_miss || ctx_.exit_reason == exit_access_boundary) {
                // The memory instruction did not execute in JIT code. Run it once
                // in the interpreter so this call makes progress and the same
                // deterministic miss cannot spin. First resolve its data page for
                // the next JIT entry (miss case only); the interpreter then
                // performs the translation/fault-delivery itself.
                if (static_cast<std::uint64_t>(vm_.pc()) == ctx_.guest_pc) {
                    if (ctx_.exit_reason == exit_tlb_miss)
                        refill_faulting_memory_instruction(ctx_.guest_pc);
                    const std::uint64_t before = interpreter_retired();
                    auto t = vm_.step();
                    last_total_steps_ += interpreter_step_count(before, t);
                    return t;
                }
            }
            return nullptr;
        }

        trap_ptr fallback(std::uint64_t) {
            ++jit_fallbacks_;
            last_jit_valid_ = false;
            last_steps_ = 0;
            const std::uint64_t before = interpreter_retired();
            auto t = vm_.step();
            last_total_steps_ = interpreter_step_count(before, t);
            return t;
        }

        trap_ptr fallback_fetched(std::uint64_t, std::uint32_t raw) {
            ++jit_fallbacks_;
            last_jit_valid_ = false;
            last_steps_ = 0;
            const std::uint64_t before = interpreter_retired();
            auto t = vm_.jit_step_fetched(raw);
            last_total_steps_ = interpreter_step_count(before, t);
            return t;
        }
    };

    template <class Backend, class... Ext>
    trap_ptr jit_step(jit_vm<Backend,Ext...>& m) { return m.jit_step(); }

} // namespace cvm2::jit
