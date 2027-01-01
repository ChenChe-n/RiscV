#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>

#include "cvm2/core/port.hpp"
#include "cvm2/machine/machine.hpp"
#include "cvm2/jit/cache/code_cache.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/memory/va_table.hpp"
#include "cvm2/jit/memory/write_hook.hpp"
#include "cvm2/jit/control/system_helpers.hpp"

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
        static constexpr bool native_branches = backend_supports_native_branches<Backend>();
        static constexpr std::size_t kDispatchOff = native_branches ? block_header_bytes : 0;

        explicit jit_vm(std::uint64_t mem_size)
            : vm_(mem_size), allocator_(), cache_(allocator_),
              pc_slots_(pc_slot_count), pc_slot_scopes_(pc_slot_count) {
            // Generated stores consult this byte array to decide whether they
            // may continue in-block. Reserve entries for all guest RAM up front
            // so the pointer published into the run context stays valid.
            cache_.ensure_page_capacity(static_cast<std::size_t>((vm_.mem().size() >> 12) + 16));
            const auto flag_capacity = cache_.page_code_flag_count();
            force_code_flags_ = std::make_unique<std::uint8_t[]>(flag_capacity);
            std::memset(force_code_flags_.get(), 1, flag_capacity);
            // Only writes through this VM's own memory instance may invalidate
            // this VM's translated blocks. Other VMs in the same process (e.g. a
            // reference interpreter next to a JIT VM) use different storage
            // subobjects and must not trigger spurious invalidations.
            hook_slot_ = register_write_hook_filtered(
                this, &jit_vm::write_hook_thunk, vm_.mem().jit_source_id());
            sfence_observer_ = vm_.mem().register_sfence_observer(
                this, &jit_vm::sfence_observer_thunk);
            pt_observer_ = vm_.mem().register_pt_observer(
                this, &jit_vm::pt_observer_thunk);
            init_ctx();
        }
        ~jit_vm() {
            pt_observer_.reset();
            sfence_observer_.reset();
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
              allocator_(), cache_(allocator_), pc_slots_(pc_slot_count),
              pc_slot_scopes_(pc_slot_count), hook_slot_(-1),
              jit_entries_(other.jit_entries_), jit_fallbacks_(other.jit_fallbacks_),
              tlb_mem_version_(other.tlb_mem_version_) {
            cache_.ensure_page_capacity(static_cast<std::size_t>((vm_.mem().size() >> 12) + 16));
            const auto flag_capacity = cache_.page_code_flag_count();
            force_code_flags_ = std::make_unique<std::uint8_t[]>(flag_capacity);
            std::memset(force_code_flags_.get(), 1, flag_capacity);
            if (other.hook_slot_ >= 0) {
                unregister_write_hook(other.hook_slot_);
                other.hook_slot_ = -1;
            }
            hook_slot_ = register_write_hook_filtered(
                this, &jit_vm::write_hook_thunk, vm_.mem().jit_source_id());
            other.sfence_observer_.reset();
            sfence_observer_ = vm_.mem().register_sfence_observer(
                this, &jit_vm::sfence_observer_thunk);
            other.pt_observer_.reset();
            if constexpr (::cvm2::isa::has<::cvm2::isa::sv32, Ext...> ||
                          ::cvm2::isa::has<::cvm2::isa::sv39, Ext...>)
                vm_.mem().mark_page_table_tracking_unknown();
            pt_observer_ = vm_.mem().register_pt_observer(
                this, &jit_vm::pt_observer_thunk);
            // vm_ and the VA table just moved: refresh every pointer/size that
            // generated code reads from the run context.
            init_ctx();
        }

        CVM_FORCE_INLINE trap_ptr step() { return jit_step(); }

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

                // Context identity and global mapping epoch are independent tags.
                // Switching contexts can reuse resident PC/VA entries while any
                // global mapping or PMP change invalidates every mapping epoch.
                const std::uint64_t context_id = vm_.mem().jit_context_id();
                const std::uint64_t mem_version =
                    vm_.mem().jit_translation_stamp(context_id, pc0, false);
                ctx_.context_id = context_id;
                if (mem_version != tlb_mem_version_) [[unlikely]] {
                    tlb_mem_version_ = mem_version;
                    // Blocks built under the old mapping must not be extended:
                    // their physical pages may no longer correspond to this VA.
                    last_jit_valid_ = false;
                    // Generated load/store code compares the entries' version
                    // against this cached copy in the run context.
                    ctx_.tlb_version = mem_version;
                }

                // 48-byte PC dispatch slot with full context, mapping, and code
                // epochs. rx_tag: 0=empty, 1=negative non-JIT, else block code.rx.
                pc_slot& cached = pc_slots_[pc_slot_index(pc0, context_id)];
                if (cached.rx_tag != 0 && cached.pc == pc0 &&
                    cached.context_id == context_id && cached.mapping_epoch == mem_version &&
                    cached.code_epoch == code_epoch_) {
                    const std::uint64_t low32 = cached.payload;
                    if (cached.rx_tag != 1)
                        return run_block_common(cached.rx_tag, static_cast<std::size_t>(low32),
                                                pc0, 0, 0, 0, false);
                    return fallback_fetched(pc0, static_cast<std::uint32_t>(low32));
                }
                if constexpr (debug_t::has_context_diag)
                    ++vm_.debug().context_diag.value.pc_slot_misses;

                const auto guest_off = static_cast<std::uint16_t>(pc0 & 0xfff);
                std::uint64_t pa_page = 0;
                std::byte* host_page = nullptr;
                block_t* b = nullptr;
                std::size_t host_off = 0;
                if (lookup_va(pc0, context_id, mem_version,
                              static_cast<std::uint8_t>(va_table::execute),
                              pa_page, host_page) &&
                    (b = cache_.find_fast(pa_page, guest_off, host_off)) != nullptr) {
                    if constexpr (debug_t::has_context_diag)
                        ++vm_.debug().context_diag.value.code_cache_hits;
                    const auto rx = reinterpret_cast<std::uint64_t>(b->code.rx);
                    const auto t_off = b->tail_guest_offset;
                    const auto t_len = b->tail_length;
                    remember_block_entry(pc0, context_id, mem_version, rx, host_off);
                    return run_block_common(rx, host_off, pc0, pa_page, t_off, t_len, true);
                }
                return jit_step_slow(pc0, context_id, mem_version, pa_page, host_page);
            }
        }

        /// Cold path: a VA/code-cache miss, an untranslated block boundary, or a
        /// direct-mapped lookup miss. Kept out of line so the hot dispatch stays
        /// small and leaf-like.
        CVM_NOINLINE trap_ptr jit_step_slow(std::uint64_t pc0, std::uint64_t context_id,
                                             std::uint64_t mem_version,
                                             std::uint64_t pa_page, std::byte* host_page) {
            // A valid TLB entry at this memory version is reused (the
            // interpreter TLB contract keeps stale translations until a fence
            // bumps the version); only a miss/version mismatch walks the page
            // tables.
            if (host_page == nullptr &&
                !resolve_code_page(pc0, context_id, mem_version, pa_page, host_page))
                return fallback(pc0);

            const auto guest_off = static_cast<std::uint16_t>(pc0 & 0xfff);
            std::size_t host_off = 0;
            block_t* b = cache_.find_fast(pa_page, guest_off, host_off);
            if (b != nullptr) {
                if constexpr (debug_t::has_context_diag)
                    ++vm_.debug().context_diag.value.code_cache_hits;
                const auto rx = reinterpret_cast<std::uint64_t>(b->code.rx);
                const auto t_off = b->tail_guest_offset;
                const auto t_len = b->tail_length;
                remember_block_entry(pc0, context_id, mem_version, rx, host_off);
                return run_block_common(rx, host_off, pc0, pa_page, t_off, t_len, true);
            }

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
                // Decode candidates from ALU/load/store/control/fence families;
                // `decode_for` marks only extension-enabled JIT-able ops and the
                // non-jit_able check below hands everything else to the interpreter.
                switch (raw & 0x7fu) {
                case 0x13: case 0x17: case 0x1b: case 0x03:
                case 0x23: case 0x33: case 0x37: case 0x3b:
                case 0x0f: case 0x73:
                    break;
                case 0x63: case 0x6f: case 0x67:
                    if constexpr (native_branches)
                        break;
                    else {
                        remember_non_jit(pc0, context_id, mem_version, pa_page, raw);
                        return fallback_fetched(pc0, raw);
                    }
                default:
                    remember_non_jit(pc0, context_id, mem_version, pa_page, raw);
                    return fallback_fetched(pc0, raw);
                }
            }
            // `decode_for` delegates to `decode` for base instructions and only
            // marks M/Zbb helper ops jit_able when those extensions are present
            // in this VM's configuration; guest VMs without them keep those ops
            // on the interpreter (illegal-instruction) path.
            const auto d = frontend::riscv::decode_for<Ext...>(raw);
            const bool is_mem = is_memory_instruction(d);
            if ((d.length != 2 && d.length != 4) ||
                (!d.jit_able && !is_mem && !is_native_control(d))) {
                remember_non_jit(pc0, context_id, mem_version, pa_page, raw);
                return fallback_fetched(pc0, raw);
            }
            // If we are about to enter directly at a load/store, resolve its
            // data page now so the very first execution can hit the JIT TLB.
            if (is_mem)
                (void)refill_data_tlb(d);

            if constexpr (native_branches && code_cache<Backend>::native_layout) {
                if (eager_run_translation_) {
                    std::array<translated_instruction, 256> run{};
                    std::size_t count = 0;
                    std::uint16_t off = guest_off;
                    auto current = d;
                    while (count < run.size()) {
                        run[count++] = {off, current};
                        if (is_block_terminator(current)) break;
                        const auto next = std::size_t(off) + current.length;
                        if (next > 4094 || count == run.size()) break;
                        std::uint16_t next_low = 0;
                        std::memcpy(&next_low, host_page + next, sizeof(next_low));
                        std::uint32_t next_raw = next_low;
                        if ((next_low & 3u) == 3u) {
                            if (next > 4092) break;
                            std::memcpy(&next_raw, host_page + next, sizeof(next_raw));
                        }
                        const auto next_decoded = frontend::riscv::decode_for<Ext...>(next_raw);
                        const bool next_mem = is_memory_instruction(next_decoded);
                        if ((next_decoded.length != 2 && next_decoded.length != 4) ||
                            (!next_decoded.jit_able && !next_mem &&
                             !is_native_control(next_decoded)) ||
                            next + next_decoded.length > 4096) break;
                        off = static_cast<std::uint16_t>(next);
                        current = next_decoded;
                    }
                    block_t* eager = cache_.create_run(pa_page, run.data(), count,
                        offsetof(jit_run_context, va_page_base),
                        offsetof(jit_run_context, guest_pc),
                        offsetof(jit_run_context, retired));
                    if (eager == nullptr) {
                        return fallback(pc0);
                    }
                    note_code_cache_create(mem_version);
                    b = eager;
                    const auto rx = reinterpret_cast<std::uint64_t>(b->code.rx);
                    if (cache_.find_fast(pa_page, guest_off, host_off) == nullptr) {
                        return fallback(pc0);
                    }
                    remember_block_entry(pc0, context_id, mem_version, rx, host_off);
                    return run_block_common(rx, host_off, pc0, pa_page,
                        b->tail_guest_offset, b->tail_length, true);
                }
            }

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
                    auto* const rx_before = found->code.rx;
                    if (!cache_.append(*found, guest_off, d,
                        offsetof(jit_run_context,va_page_base), offsetof(jit_run_context,guest_pc),
                        offsetof(jit_run_context,retired))) {
                        found = nullptr;
                    } else if (found->code.rx != rx_before) {
                        bump_code_epoch();
                    }
                } else {
                    found = nullptr;
                }
            }
            if (found == nullptr) {
                const auto before = cache_.blocks_created();
                found = cache_.create(pa_page, guest_off, d,
                    offsetof(jit_run_context,va_page_base), offsetof(jit_run_context,guest_pc),
                    offsetof(jit_run_context,retired));
                if (found == nullptr)
                    return fallback(pc0);
                if (cache_.blocks_created() != before)
                    note_code_cache_create(mem_version);
            }
            // Re-resolve to refresh the direct-mapped slot and pick up the
            // (possibly relocated) code slot's entry offset.
            b = cache_.find_fast(pa_page, guest_off, host_off);
            if (b == nullptr)
                return fallback(pc0);
            if constexpr (debug_t::has_context_diag)
                ++vm_.debug().context_diag.value.code_cache_hits;
            const auto rx = reinterpret_cast<std::uint64_t>(b->code.rx);
            const auto t_off = b->tail_guest_offset;
            const auto t_len = b->tail_length;
            remember_block_entry(pc0, context_id, mem_version, rx, host_off);
            return run_block_common(rx, host_off, pc0, pa_page, t_off, t_len, true);
        }

        regs_t& regs() noexcept { return vm_.regs(); }
        const regs_t& regs() const noexcept { return vm_.regs(); }
        /// The wrapped interpreter VM itself, for host APIs that specifically
        /// take `vm<Ext...>&` (loader, device-tree generation, ...).
        vm_t& inner() noexcept { return vm_; }
        const vm_t& inner() const noexcept { return vm_; }
        memory_t& mem() noexcept { return vm_.mem(); }
        const memory_t& mem() const noexcept { return vm_.mem(); }
        /// Opt in to conservative PTE-page write tracking used to elide clean
        /// global SFENCE.VMA epoch bumps. Call before the first guest step or
        /// page walk: this API does not discover tables reached before tracking
        /// starts. The default is disabled. Enabling advances the mapping epoch
        /// and can fail closed if the tracker has become unknown. Once tracking
        /// has been disabled after activation, it cannot be safely re-enabled
        /// on this memory object.
        bool enable_page_table_write_tracking(bool enabled = true) noexcept
            requires (::cvm2::isa::has<::cvm2::isa::sv32, Ext...> ||
                      ::cvm2::isa::has<::cvm2::isa::sv39, Ext...>) {
            return vm_.mem().set_page_table_tracking_enabled(enabled);
        }
        vio_t& io() noexcept { return vm_.io(); }
        debug_t& debug() noexcept { return vm_.debug(); }
        const debug_t& debug() const noexcept { return vm_.debug(); }
        std::uint64_t pc() const noexcept { return vm_.pc(); }
        bool waiting() const noexcept { return vm_.waiting(); }
        void wake() noexcept { vm_.wake(); }
        cpu_t& cpu() noexcept { return vm_.cpu(); }
        const cpu_t& cpu() const noexcept { return vm_.cpu(); }
        void reset() noexcept {
            if constexpr (::cvm2::isa::has<::cvm2::isa::sv32, Ext...> ||
                          ::cvm2::isa::has<::cvm2::isa::sv39, Ext...>) {
                vm_.mem().mark_page_table_tracking_unknown();
                vm_.mem().invalidate_translation(typename memory_t::jit_sfence_scope{});
            }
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
            ctx_.stop_pc = ~std::uint64_t{0};
            ctx_.indirect_target_va = 0;
            ctx_.link_src_pa = 0;
            ctx_.link_block_id = 0;
            ctx_.link_slot_id = 0;
            ctx_.jalr_align_mask = ::cvm2::isa::has<::cvm2::isa::c, Ext...>
                ? std::uint64_t{1} : std::uint64_t{3};
        }
        void set_eager_translation(bool enabled) noexcept { eager_run_translation_ = enabled; }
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
        void set_jit_stop_pc(std::uint64_t pc) noexcept { ctx_.stop_pc = pc; }
        void invalidate_write(std::uint64_t pa, std::uint64_t len, bool report_pt = true) {
            if constexpr (::cvm2::isa::has<::cvm2::isa::sv32, Ext...> ||
                          ::cvm2::isa::has<::cvm2::isa::sv39, Ext...>) {
                if (report_pt)
                    (void)vm_.mem().note_page_table_write(
                        pa, len, ::cvm2::detail::memory::pt_write_source::jit_inline);
            }
            // The PC dispatch cache holds raw block pointers, so it must be
            // invalidated whenever a block can actually have been removed.
            const bool removed = cache_.invalidate_write(pa, len);
            const auto flags = cache_.page_code_flags();
            const std::size_t ppn = static_cast<std::size_t>(pa >> 12);
            const bool code_page = len != 0 && flags != nullptr &&
                ppn < cache_.page_code_flag_count() &&
                (flags[ppn] & code_cache<Backend>::page_flag_code) != 0;
            if (removed || code_page)
                bump_code_epoch();
            last_jit_valid_ = false;
        }

    private:
        friend struct jit_vm_test_access;
        using guest_op = frontend::riscv::guest_op;
        using block_t = typename code_cache<Backend>::block;

        /// One PC-keyed dispatch slot. `negative` marks an instruction that is
        /// never translated (branch/jump/CSR/illegal encoding); executing it via
        /// `fallback` is always semantically correct even if the code bytes later
        /// change, because the interpreter re-fetches and re-decodes the
        /// instruction. A positive entry is invalidated whenever a block is
        /// removed (code epoch), the full mapping epoch changes, or the stable
        /// context identity changes.
        struct pc_slot {
            std::uint64_t pc = 0;
            std::uint64_t context_id = 0;
            std::uint64_t mapping_epoch = 0;
            std::uint64_t code_epoch = 0;
            std::uint64_t rx_tag = 0;
            std::uint64_t payload = 0;
        };
        static_assert(sizeof(pc_slot) == 48);
        struct pc_slot_scope {
            std::uint16_t asid = 0;
            std::uint8_t leaf_shift = 0;
            bool pte_global = false;
            bool translated = false;
            bool valid = false;
        };
        static constexpr unsigned pc_slot_bits = 14;
        static constexpr std::size_t pc_slot_count = std::size_t{1} << pc_slot_bits;

        vm_t vm_;
        ::cvm2::detail::memory::sfence_observer_handle sfence_observer_{};
        ::cvm2::detail::memory::pt_observer_handle pt_observer_{};
        std::unique_ptr<std::uint8_t[]> force_code_flags_;  // all-ones flags: force conservative store exits while an LR/SC reservation is armed
        va_table va_table_{512};
        jit_code_allocator allocator_;
        code_cache<Backend> cache_;
        jit_run_context ctx_{};
        std::vector<pc_slot> pc_slots_;
        // Keep translation identity separate from the dispatch record consumed
        // on the hot path. Entries are refreshed whenever their PC slot is
        // written and start empty after a JIT VM move, like pc_slots_.
        std::vector<pc_slot_scope> pc_slot_scopes_;
        int hook_slot_ = -1;
        std::uint64_t last_steps_ = 0, last_total_steps_ = 0, jit_entries_ = 0, jit_fallbacks_ = 0;
        std::uint64_t last_retired_pc_ = 0, last_retired_pa_page_ = 0;
        std::uint16_t last_retired_pa_offset_ = 0, last_block_guest_end_ = 0;
        std::uint8_t last_retired_len_ = 0;
        std::uint64_t tlb_mem_version_ = 0;
        std::uint64_t code_epoch_ = 1;
        struct diag_create_tracker {
            std::uint64_t last_version = 0;
            bool seen = false;
        };
        struct no_diag_create_tracker {};
        CVM_NO_UNIQUE_ADDRESS std::conditional_t<debug_t::has_context_diag,
            diag_create_tracker, no_diag_create_tracker> diag_create_{};
        std::size_t va_mask_ = 255;
        bool last_jit_valid_ = false;

        static bool sfence_observer_thunk(void* owner,
                                          const typename memory_t::jit_sfence_scope& scope) noexcept {
            return static_cast<jit_vm*>(owner)->invalidate_sfence_cache(scope);
        }

        static bool pt_observer_thunk(void* owner, std::uint64_t ppn) noexcept {
            return static_cast<jit_vm*>(owner)->cache_.mark_pt_page(
                static_cast<std::size_t>(ppn));
        }

        bool invalidate_sfence_cache(const typename memory_t::jit_sfence_scope& scope) noexcept {
            if constexpr (debug_t::has_context_diag)
                ++vm_.debug().context_diag.value.sfence_observer_callbacks;
            bool exact = true;
            for (std::size_t i = 0; i < pc_slots_.size(); ++i) {
                auto& slot = pc_slots_[i];
                if (slot.rx_tag == 0)
                    continue;
                const auto& metadata = pc_slot_scopes_[i];
                if (!metadata.valid) {
                    if (scope.va || scope.asid)
                        exact = false;
                    else {
                        slot.rx_tag = 0;
                        pc_slot_scopes_[i] = {};
                    }
                    continue;
                }
                if (!metadata.translated)
                    continue; // bare identity mappings have no SFENCE translation state
                if (metadata.pte_global) {
                    if (!scope.include_global) continue;
                } else if (scope.asid && metadata.asid != *scope.asid) {
                    continue;
                }
                if (scope.va) {
                    if (metadata.leaf_shift < 12 || metadata.leaf_shift >= 63) {
                        exact = false;
                        continue;
                    }
                    const auto mask = (std::uint64_t{1} << metadata.leaf_shift) - 1;
                    if ((slot.pc & ~mask) != (*scope.va & ~mask))
                        continue;
                }
                {
                    slot.rx_tag = 0;
                    pc_slot_scopes_[i] = {};
                }
            }
            if (!va_table_.invalidate_scoped(scope.va, scope.asid, scope.include_global))
                exact = false;
            if (!exact) {
                if constexpr (debug_t::has_context_diag)
                    ++vm_.debug().context_diag.value.sfence_leaf_metadata_fallbacks;
            }
            cache_.invalidate_native_links_scoped(scope.va, scope.asid,
                                                   scope.include_global,
                                                   vm_.mem().jit_version());
            return exact;
        }
#if defined(CVM_TEST_LAZY_TRANSLATION)
        bool eager_run_translation_ = false;
#else
        bool eager_run_translation_ = true;
#endif

        static std::size_t pc_slot_index(std::uint64_t pc, std::uint64_t context_id) noexcept {
            const std::uint64_t hash = pc * 0x9E3779B97F4A7C15ull +
                                       context_id * 0xD6E8FEB86659FD93ull;
            return static_cast<std::size_t>(hash >> (64 - pc_slot_bits));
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

        void remember_block_entry(std::uint64_t pc0, std::uint64_t context_id,
                                  std::uint64_t mem_version,
                                  std::uint64_t rx, std::size_t host_off) noexcept {
            const auto index = pc_slot_index(pc0, context_id);
            pc_slot& slot = pc_slots_[index];
            slot.pc = pc0;
            slot.context_id = context_id;
            slot.mapping_epoch = mem_version;
            slot.code_epoch = code_epoch_;
            slot.rx_tag = rx;
            slot.payload = host_off;
            remember_pc_scope(index, pc0, context_id);
        }

        void remember_non_jit(std::uint64_t pc0, std::uint64_t context_id,
                              std::uint64_t mem_version,
                              std::uint64_t pa_page, std::uint32_t raw) noexcept {
            const std::size_t ppn = static_cast<std::size_t>(pa_page >> 12);
            const auto flags = cache_.page_code_flags();
            if (flags == nullptr || ppn >= cache_.page_code_flag_count() ||
                (flags[ppn] & code_cache<Backend>::page_flag_code) == 0)
                return; // only cache raw words on pages that hold translated blocks
            const auto index = pc_slot_index(pc0, context_id);
            pc_slot& slot = pc_slots_[index];
            slot.pc = pc0;
            slot.context_id = context_id;
            slot.mapping_epoch = mem_version;
            slot.code_epoch = code_epoch_;
            slot.rx_tag = 1;
            slot.payload = raw;
            remember_pc_scope(index, pc0, context_id);
        }

        void remember_pc_scope(std::size_t index, std::uint64_t pc0,
                               std::uint64_t context_id) noexcept {
            typename memory_t::jit_page_info info{};
            if (vm_.mem().jit_query_page(pc0, info) && info.context_id == context_id)
                pc_slot_scopes_[index] = {info.asid, info.leaf_shift, info.pte_global,
                                          info.translated, true};
            else
                pc_slot_scopes_[index] = {};
        }

        /// Publish the run-context fields that depend only on stable object
        /// addresses. Called once from each constructor (and therefore again
        /// after a move, when vm_ and the VA table have new addresses); the
        /// remaining fields are refreshed per block entry.
        void init_ctx() noexcept {
            ctx_.stop_pc = ~std::uint64_t{0};
            ctx_.indirect_target_va = 0;
            ctx_.link_src_pa = 0;
            ctx_.link_block_id = 0;
            ctx_.link_slot_id = 0;
            ctx_.jalr_align_mask = ::cvm2::isa::has<::cvm2::isa::c, Ext...>
                ? std::uint64_t{1} : std::uint64_t{3};
            // RV32 configurations always use the interpreter; the run-context
            // pointer width (uint64_t) only matches the RV64 register file.
            if constexpr (is_rv64) {
                va_mask_ = va_table_.mask();
                ctx_.x = vm_.regs().x.x.data();
                ctx_.tlb = &va_table_;
                ctx_.tlb_entries = va_table_.data();
                ctx_.tlb_count = va_table_.size();
                ctx_.tlb_mask = va_table_.mask();
                ctx_.context_id = vm_.mem().jit_context_id();
                ctx_.tlb_version =
                    vm_.mem().jit_translation_stamp(ctx_.context_id, 0, false);
                ctx_.page_code_flags = cache_.page_code_flags();
                ctx_.page_code_flag_count = cache_.page_code_flag_count();
                ctx_.tlb_retry_mem = this;
                ctx_.tlb_retry_fn = &jit_vm::tlb_retry_thunk_static;
                ctx_.system_self = this;
                ctx_.system_fn = &jit_vm::system_thunk_static;
            }
        }

        /// Equivalent to `va_table_.lookup(va, context_id, version, required,
        /// pa_page, &host_page)` (which requires a non-null host page). `va_table_` is
        /// always constructed with its default power-of-two entry count and is
        /// never resized, so indexing with the mask is identical to the
        /// table's runtime `vpn % size()` while avoiding a division per entry.
        CVM_FORCE_INLINE bool lookup_va(std::uint64_t va, std::uint64_t context_id,
                                        std::uint64_t version,
                                        std::uint8_t required, std::uint64_t& pa_page,
                                        std::byte*& host_page) noexcept {
            const auto vpn = va >> 12;
            const auto& e = va_table_.data()[
                static_cast<std::size_t>(vpn + context_id) & va_mask_];
            if (!e.valid || e.vpn != vpn || e.context_id != context_id ||
                e.version != version ||
                (e.permissions & required) != required || e.host_page == nullptr) {
                if constexpr (debug_t::has_context_diag)
                    ++vm_.debug().context_diag.value.jit_va_table_misses;
                return false;
            }
            pa_page = e.ppn << 12;
            host_page = e.host_page;
            return true;
        }

        /// Enter `b` at `host_off` and account for its exit. Always inlined into
        /// the two dispatch sites so the block-entry setup lives in one place.
        CVM_FORCE_INLINE trap_ptr run_block_common(std::uint64_t base_rx,
                                                   std::size_t host_off, std::uint64_t pc0,
                                                   std::uint64_t pa_page,
                                                   std::uint16_t tail_off, std::uint8_t tail_len,
                                                   bool update_append) {
            using fn_t = void(*)(jit_run_context*);
            auto fn = reinterpret_cast<fn_t>(base_rx + kDispatchOff);
            const auto entry_host = base_rx + host_off;
            ctx_.va_page_base = pc0 & ~std::uint64_t{0xfff};
            ctx_.exit_reason = exit_block_end;
            ctx_.store_len = 0;
            ctx_.entry_host = entry_host;
            const auto flag_count = cache_.page_code_flag_count();
            if constexpr (has_a) {
                if (vm_.mem().resv().idle()) {
                    if (ctx_.page_code_flags != cache_.page_code_flags() ||
                        ctx_.page_code_flag_count != flag_count) {
                        ctx_.page_code_flags = cache_.page_code_flags();
                        ctx_.page_code_flag_count = flag_count;
                    }
                } else {
                    // Armed reservation: every store must exit conservatively so
                    // finish_block can call resv().note_store(). An all-ones
                    // flag array selects that path without a null/non-null branch
                    // on the store fast path.
                    ctx_.page_code_flags = force_code_flags_.get();
                    ctx_.page_code_flag_count = flag_count;
                }
            } else if (ctx_.page_code_flag_count != flag_count) {
                ctx_.page_code_flags = cache_.page_code_flags();
                ctx_.page_code_flag_count = flag_count;
            }
            fn(&ctx_);
            return finish_block(pa_page, tail_off, tail_len, tail_off, update_append);
        }

        static constexpr bool is_memory_instruction(
            const frontend::riscv::decoded_instruction& d) noexcept {
            // Compressed loads/stores (length 2) are translated too. The EA is
            // always x[d.rs1] + d.imm and the width is d.funct3, independent of
            // the instruction encoding length.
            return (d.length == 2 || d.length == 4) &&
                   (d.op == guest_op::load || d.op == guest_op::store);
        }

        static constexpr bool is_native_control(
            const frontend::riscv::decoded_instruction& d) noexcept {
            return native_branches &&
                (d.op == guest_op::branch || d.op == guest_op::jal || d.op == guest_op::jalr) &&
                (d.length == 2 || d.length == 4);
        }

        static constexpr bool is_block_terminator(
            const frontend::riscv::decoded_instruction& d) noexcept {
            return is_native_control(d) ||
                d.op == guest_op::satp_write || d.op == guest_op::sfence_vma;
        }

        /// Resolve the code page for `pc0` without re-walking page tables when the
        /// JIT VA table already holds a valid entry for this memory version.
        /// A cached entry without execute permission is a hit too: the interpreter
        /// TLB would fault on the stale PTE rather than see a newer one, so the
        /// caller hands the instruction to the interpreter. Returns false whenever
        /// the interpreter must run the instruction.
        bool resolve_code_page(std::uint64_t pc0, std::uint64_t context_id,
                               std::uint64_t mem_version,
                               std::uint64_t& pa_page, std::byte*& host_page) {
            const auto vpn = pc0 >> 12;
            const auto& e = va_table_.data()[
                static_cast<std::size_t>(vpn + context_id) & va_mask_];
            if (e.valid && e.vpn == vpn && e.context_id == context_id &&
                e.version == mem_version &&
                e.host_page != nullptr) {
                if ((e.permissions & static_cast<std::uint8_t>(va_table::execute)) == 0)
                    return false;
                pa_page = e.ppn << 12;
                host_page = e.host_page;
                return true;
            }
            typename memory_t::jit_page_info page{};
            if (!vm_.mem().jit_query_page(pc0, page))
                return false;
            // Fetching must be allowed to execute; a present-but-non-exec code
            // page has to fault in the interpreter instead.
            if ((page.permissions & static_cast<std::uint8_t>(va_table::execute)) == 0)
                return false;
            if (page.context_id != context_id || page.version != mem_version)
                return false;
            va_table_.insert(pc0, page.pa_page, context_id, page.version,
                             page.permissions, page.host_page, page.pte_global, page.asid,
                             page.leaf_shift, !page.translated);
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
            const std::uint64_t context_id = vm_.mem().jit_context_id();
            const std::uint64_t version = vm_.mem().jit_translation_stamp(context_id, ea, false);
            std::uint64_t cached_pa = 0;
            std::byte* cached_host = nullptr;
            // TLB first: a valid entry for this memory version is authoritative
            // until a fence/context change bumps the version. Re-walking the page
            // tables here would observe host PTE writes that the interpreter TLB
            // (correctly) does not see until sfence.vma. If the cached entry lacks
            // the required permission, keep it and let the interpreter handle the
            // access with its own stale translation.
            if (lookup_va(ea, context_id, version, 0, cached_pa, cached_host)) {
                return lookup_va(ea, context_id, version, need, cached_pa, cached_host);
            }
            typename memory_t::jit_page_info info{};
            if (!vm_.mem().jit_query_page(ea, info))
                return false;
            if ((info.permissions & need) != need)
                return false;
            if (info.context_id != context_id || info.version != version)
                return false;
            va_table_.insert(ea, info.pa_page, context_id, info.version, info.permissions,
                             info.host_page, info.pte_global, info.asid, info.leaf_shift,
                             !info.translated);
            return true;
        }

        bool tlb_retry_refill(jit_run_context* ctx, std::uint64_t ea, bool is_store) noexcept {
            const std::uint64_t context_id = vm_.mem().jit_context_id();
            const std::uint64_t version =
                vm_.mem().jit_translation_stamp(context_id, ea, false);
            if (ctx == nullptr || ctx->tlb_version != version ||
                ctx->context_id != context_id)
                return false;
            const std::uint8_t need = static_cast<std::uint8_t>(
                is_store ? va_table::write : va_table::read);
            std::uint64_t cached_pa = 0;
            std::byte* cached_host = nullptr;
            if (lookup_va(ea, context_id, version, 0, cached_pa, cached_host))
                return lookup_va(ea, context_id, version, need, cached_pa, cached_host);
            typename memory_t::jit_page_info info{};
            if (!vm_.mem().jit_query_page(ea, info) ||
                (info.permissions & need) != need || info.host_page == nullptr ||
                info.version != version)
                return false;
            if (info.context_id != context_id || info.version != version)
                return false;
            va_table_.insert(ea, info.pa_page, context_id, info.version, info.permissions,
                             info.host_page, info.pte_global, info.asid, info.leaf_shift,
                             !info.translated);
            return true;
        }

        static std::uint64_t tlb_retry_thunk_static(void* self_ptr, jit_run_context* ctx_ptr,
                                                    std::uint64_t ea,
                                                    std::uint64_t is_store) noexcept {
            auto* self = static_cast<jit_vm*>(self_ptr);
            return self->tlb_retry_refill(ctx_ptr, ea, is_store != 0) ? 1u : 0u;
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
            const auto context_id = vm_.mem().jit_context_id();
            if (!lookup_va(va, context_id,
                           vm_.mem().jit_translation_stamp(context_id, va, false),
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
            static_cast<jit_vm*>(p)->invalidate_write(pa, len, false);
        }

        static std::uint64_t system_thunk_static(void* self, std::uint32_t raw,
                                                 std::uint64_t rs1,
                                                 std::uint64_t rs2) noexcept {
            auto& owner = *static_cast<jit_vm*>(self);
            if constexpr (::cvm2::detail::deliver::enabled<regs_t> &&
                          ::cvm2::isa::has<::cvm2::isa::zicsr, Ext...>) {
                auto trap = system_helpers::execute(raw, rs1, rs2,
                    owner.vm_.regs(), owner.vm_.mem(), owner.vm_.io());
                return trap ? 0 : 1;
            } else {
                (void)raw;
                (void)rs1;
                (void)rs2;
                return 0;
            }
        }

        /// Shared post-execution path for both the fast and slow block entry.
        /// `pa_page` and the tail metadata are passed by value: the block that
        /// was entered has already returned, and anything below may invalidate
        /// it, so it must not be dereferenced via the cache any more.
        CVM_FORCE_INLINE trap_ptr finish_block(std::uint64_t pa_page,
                              std::uint16_t tail_guest_offset,
                              std::uint8_t tail_length,
                              std::uint16_t block_guest_end,
                              bool update_append = true) {
            const std::uint64_t retired = ctx_.retired;
            const bool full_block = ctx_.exit_reason == exit_block_end;
            last_steps_ = retired;
            last_total_steps_ = retired;
            vm_.regs().pc = ctx_.guest_pc;

            if (retired != 0) {
                if (!update_append) {
                    last_jit_valid_ = false;
                } else if (full_block) {
                    // A normal block exit retires the whole suffix from the entry
                    // point to the tail, so the last retired instruction is always
                    // the block's last instruction.
                    const auto expected_pc = ctx_.va_page_base + tail_guest_offset + tail_length;
                    if constexpr (native_branches) {
                        if (ctx_.guest_pc != expected_pc) {
                            // A linked downstream block may end normally, but the
                            // entry block's tail metadata is no longer applicable.
                            last_jit_valid_ = false;
                        } else {
                            last_retired_pc_ = ctx_.va_page_base + tail_guest_offset;
                            last_retired_pa_page_ = pa_page;
                            last_retired_pa_offset_ = tail_guest_offset;
                            last_retired_len_ = tail_length;
                            last_block_guest_end_ = block_guest_end;
                            last_jit_valid_ = true;
                        }
                    } else {
                        last_retired_pc_ = ctx_.va_page_base + tail_guest_offset;
                        last_retired_pa_page_ = pa_page;
                        last_retired_pa_offset_ = tail_guest_offset;
                        last_retired_len_ = tail_length;
                        last_block_guest_end_ = block_guest_end;
                        last_jit_valid_ = true;
                    }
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
            if (ctx_.store_len != 0) [[unlikely]] {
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

            // The shared SYSTEM helper rejected the instruction without changing
            // architectural state. Re-enter the interpreter with the exact word
            // only if the block-boundary interrupt sample left PC at that word.
            if (ctx_.exit_reason == exit_system_trap &&
                static_cast<std::uint64_t>(vm_.pc()) == ctx_.guest_pc) [[unlikely]] {
                ++jit_fallbacks_;
                if constexpr (debug_t::has_context_diag)
                    ++vm_.debug().context_diag.value.system_csr_fallbacks;
                last_jit_valid_ = false;
                const auto before = interpreter_retired();
                auto t = vm_.jit_step_fetched(ctx_.system_raw);
                last_total_steps_ += interpreter_step_count(before, t);
                return t;
            }

            ++jit_entries_;

            if (ctx_.exit_reason == exit_tlb_miss || ctx_.exit_reason == exit_access_boundary) [[unlikely]] {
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
            if constexpr (native_branches) {
                if (ctx_.exit_reason == exit_link_miss && ctx_.store_len == 0)
                    return resolve_native_link_miss();
            }
            return nullptr;
        }

        CVM_NOINLINE trap_ptr resolve_native_link_miss() {
            if constexpr (debug_t::has_context_diag)
                ++vm_.debug().context_diag.value.native_link_resolver_entries;
            // The branch/jump already retired inside JIT machine code. Per exact
            // instruction semantics, never execute target instructions (or deliver
            // target fetch page faults) inside this same m.step() call: patch the
            // native link slot in place if target is already compiled, and return
            // with vm.pc = target_va. The next m.step() fetches and executes target.
            const std::uint64_t target_va = ctx_.guest_pc;
            if (static_cast<std::uint64_t>(vm_.pc()) != target_va)
                return nullptr;
            if (target_va == ctx_.stop_pc)
                return nullptr;
            const std::uint64_t src_pa = ctx_.link_src_pa;
            const std::uint64_t src_block_id = ctx_.link_block_id;
            const std::uint64_t slot_id = ctx_.link_slot_id;
            const std::uint64_t context_id = vm_.mem().jit_context_id();
            const std::uint64_t mapping_epoch =
                vm_.mem().jit_translation_stamp(context_id, target_va, false);
            std::uint64_t target_pa_page = 0;
            std::byte* target_host_page = nullptr;
            if (resolve_code_page(target_va, context_id, mapping_epoch,
                                  target_pa_page, target_host_page)) {
                if constexpr (requires(code_cache<Backend>& c) {
                    c.relink_native_link(std::uint64_t{}, std::uint64_t{}, std::uint64_t{},
                                         std::uint64_t{}, std::uint64_t{}, std::uint64_t{},
                                         std::uint64_t{}, native_link_target_scope{});
                }) {
                    native_link_target_scope target_scope{};
                    const auto vpn = target_va >> 12;
                    const auto table_index =
                        static_cast<std::size_t>(vpn + context_id) & va_mask_;
                    const auto& entry = va_table_.data()[table_index];
                    if (entry.valid && entry.vpn == vpn && entry.context_id == context_id &&
                        entry.version == mapping_epoch) {
                        target_scope.va = target_va;
                        target_scope.asid = entry.asid;
                        target_scope.leaf_shift = va_table_.leaf_shift_at(table_index);
                        target_scope.global = entry.pte_global;
                        target_scope.translated = !va_table_.identity_at(table_index);
                        target_scope.known = true;
                    } else {
                        typename memory_t::jit_page_info page{};
                        if (vm_.mem().jit_query_page(target_va, page) &&
                            page.context_id == context_id && page.version == mapping_epoch &&
                            (page.pa_page & ~std::uint64_t{0xfff}) == target_pa_page) {
                            target_scope.va = target_va;
                            target_scope.asid = page.asid;
                            target_scope.leaf_shift = page.leaf_shift;
                            target_scope.global = page.pte_global;
                            target_scope.translated = page.translated;
                            target_scope.known = true;
                        }
                    }
                    const bool relinked = cache_.relink_native_link(
                        src_pa, src_block_id, slot_id, target_va, target_pa_page,
                        context_id, mapping_epoch, target_scope);
                    if constexpr (debug_t::has_context_diag) {
                        if (relinked) ++vm_.debug().context_diag.value.native_link_relinks;
                        else ++vm_.debug().context_diag.value.native_link_relink_failures;
                    }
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

        CVM_FORCE_INLINE trap_ptr fallback_fetched(std::uint64_t, std::uint32_t raw) {
            ++jit_fallbacks_;
            if constexpr (debug_t::has_context_diag)
                if ((raw & 0x7fu) == 0x73u)
                    ++vm_.debug().context_diag.value.system_csr_fallbacks;
            last_jit_valid_ = false;
            last_steps_ = 0;
            const std::uint64_t before = interpreter_retired();
            bool handled = false;
            auto t = vm_.jit_exec_control_fast(raw, handled);
            if (!handled) {
                t = vm_.jit_step_fetched(raw);
            }
            last_total_steps_ = interpreter_step_count(before, t);
            return t;
        }

        void note_code_cache_create(std::uint64_t version) noexcept {
            if constexpr (debug_t::has_context_diag) {
                auto& s = vm_.debug().context_diag.value;
                ++s.code_cache_creates;
                if (diag_create_.seen && diag_create_.last_version != version)
                    ++s.code_cache_creations_after_version_change;
                diag_create_.seen = true;
                diag_create_.last_version = version;
            }
        }
    };

    template <class Backend, class... Ext>
    trap_ptr jit_step(jit_vm<Backend,Ext...>& m) { return m.jit_step(); }

} // namespace cvm2::jit
