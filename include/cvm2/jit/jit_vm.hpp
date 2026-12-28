#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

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
            : vm_(mem_size), allocator_(), cache_(allocator_) {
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
              allocator_(), cache_(allocator_), hook_slot_(-1),
              jit_entries_(other.jit_entries_), jit_fallbacks_(other.jit_fallbacks_),
              tlb_mem_version_(other.tlb_mem_version_) {
            cache_.ensure_page_capacity(static_cast<std::size_t>((vm_.mem().size() >> 12) + 16));
            if (other.hook_slot_ >= 0) {
                unregister_write_hook(other.hook_slot_);
                other.hook_slot_ = -1;
            }
            hook_slot_ = register_write_hook_filtered(
                this, &jit_vm::write_hook_thunk, vm_.mem().jit_source_id());
        }

        trap_ptr step() { return jit_step(); }

        trap_ptr jit_step() {
            last_steps_ = 0;
            last_total_steps_ = 0;
            const std::uint64_t pc0 = static_cast<std::uint64_t>(vm_.pc());
            if constexpr (!is_rv64) {
                // RV32 (and any other non-RV64 configuration) always uses the
                // interpreter; keeping the class usable lets the test macro
                // switch instantiate it for every ISA configuration.
                return fallback(pc0);
            } else {
                // Compressed 16-bit instructions may sit at 2-byte alignment, so
                // only odd PCs are unaligned. A 32-bit instruction at offset 4094
                // would cross the page and is left to the interpreter.
                if ((pc0 & 1) != 0 || (pc0 & 0xfff) > 4094)
                    return fallback(pc0);

                // A mapping/permission/privilege change bumps mem().jit_version().
                // Entries carry the version they were resolved with, so old
                // entries miss in machine code; clearing here also bounds stale
                // direct-mapped entries and bumps the table's own generation.
                const std::uint64_t mem_version = vm_.mem().jit_version();
                if (mem_version != tlb_mem_version_) {
                    tlb_mem_version_ = mem_version;
                    va_table_.clear();
                    // Blocks built under the old mapping must not be extended:
                    // their physical pages may no longer correspond to this VA.
                    last_jit_valid_ = false;
                }

                const auto guest_off = static_cast<std::uint16_t>(pc0 & 0xfff);
                block_t* b = nullptr;
                std::uint64_t pa_page = 0;
                std::byte* host_page = nullptr;
                std::size_t host_off = 0;

                // Fast path: the VA->PA page and its execute permission were
                // already proved for this memory version and a translated block
                // covers this exact guest offset. No jit_query_page, no
                // instruction fetch, no decode and no data-TLB refill.
                {
                    if (va_table_.lookup(pc0, mem_version,
                                         static_cast<std::uint8_t>(va_table::execute),
                                         pa_page, &host_page)) {
                        b = cache_.find(pa_page, guest_off);
                        if (b != nullptr) {
                            host_off = b->entry(guest_off);
                            if (host_off == code_block::no_entry)
                                b = nullptr;
                        }
                    }
                }

                if (b == nullptr) {
                    // Slow path: first translation of this guest offset, or the
                    // VA TLB / code cache missed. A valid TLB entry at this
                    // memory version is reused (the interpreter TLB contract
                    // keeps stale translations until a fence bumps the version);
                    // only a miss/version mismatch walks the page tables.
                    if (!resolve_code_page(pc0, mem_version, pa_page, host_page))
                        return fallback(pc0);

                    // Read the instruction from the resolved host page. This is
                    // the instruction-fetch equivalent of the interpreter's TLB
                    // hit path: a valid cached translation never re-walks.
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
                    }
                    const auto d = frontend::riscv::decode(raw);
                    const bool is_mem = is_memory_instruction(d);
                    if ((d.length != 2 && d.length != 4) || (!d.jit_able && !is_mem))
                        return fallback(pc0);
                    // If we are about to enter directly at a load/store, resolve its
                    // data page now so the very first execution can hit the JIT TLB.
                    if (is_mem)
                        (void)refill_data_tlb(d);

                    auto* found = cache_.find(pa_page, guest_off);
                    if (found == nullptr) {
                        const bool can_append = last_jit_valid_ &&
                            last_retired_pc_ + last_retired_len_ == pc0 &&
                            (last_retired_pc_ >> 12) == (pc0 >> 12) &&
                            last_retired_pa_page_ == pa_page &&
                            last_block_guest_end_ == last_retired_pa_offset_;
                        if (can_append) {
                            found = cache_.find(pa_page, last_block_guest_end_);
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
                    }
                    b = found;
                    host_off = b->entry(guest_off);
                    if (host_off == code_block::no_entry)
                        return fallback(pc0);
                }

                // Copy everything the exit bookkeeping needs out of the block
                // BEFORE entering generated code. Nothing below may dereference
                // `b`: interpreter fallback, interrupt sampling and the store
                // invalidation path can all remove it from the cache.
                const auto& tail = b->instructions.back();
                const std::uint16_t tail_guest_offset = tail.guest_offset;
                const std::uint8_t tail_length = tail.inst.length;
                const std::uint16_t block_guest_end = b->last_guest_offset();
                using fn_t = void(*)(jit_run_context*);
                auto fn = reinterpret_cast<fn_t>(b->code.rx);
                const auto entry_host =
                    reinterpret_cast<std::uint64_t>(b->code.rx) + host_off;

                // Persistent run context: set every field generated code may
                // read. Scalar stores avoid a full zero-init on each call and
                // refresh pointers/array sizes after any reallocation.
                ctx_.x = vm_.regs().x.x.data();
                ctx_.tlb = &va_table_;
                ctx_.va_page_base = pc0 & ~std::uint64_t{0xfff};
                ctx_.guest_pc = pc0;
                ctx_.retired = 0;
                ctx_.exit_reason = exit_block_end;
                ctx_.tlb_entries = va_table_.data();
                ctx_.tlb_count = va_table_.size();
                ctx_.tlb_version = mem_version;
                ctx_.store_pa = 0;
                ctx_.store_len = 0;
                ctx_.entry_host = entry_host;
                // An inline store may continue in the block without reporting
                // store_pa/store_len. That is only safe when it cannot bypass an
                // LR/SC reservation invalidation: with A enabled and a reservation
                // armed, keep the flags unpublished so stores take the
                // conservative exit_store_retired path (which calls note_store).
                if constexpr (has_a) {
                    if (vm_.mem().resv().idle()) {
                        ctx_.page_code_flags = cache_.page_code_flags();
                        ctx_.page_code_flag_count = cache_.page_code_flag_count();
                    } else {
                        ctx_.page_code_flags = nullptr;
                        ctx_.page_code_flag_count = 0;
                    }
                } else {
                    ctx_.page_code_flags = cache_.page_code_flags();
                    ctx_.page_code_flag_count = cache_.page_code_flag_count();
                }

                // Linear block layout: [prologue_dispatch][I0]...[Ik][exit_stub].
                // Always enter at offset 0; the shared prologue loads
                // ctx.entry_host and jumps to the selected instruction body.
                fn(&ctx_);
                return finish_block(pa_page, tail_guest_offset, tail_length, block_guest_end);
            }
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
            cache_.invalidate_write(pa, len);
            last_jit_valid_ = false;
        }

    private:
        using guest_op = frontend::riscv::guest_op;
        using block_t = typename code_cache<Backend>::block;

        vm_t vm_;
        va_table va_table_;
        jit_code_allocator allocator_;
        code_cache<Backend> cache_;
        jit_run_context ctx_{};
        int hook_slot_ = -1;
        std::uint64_t last_steps_ = 0, last_total_steps_ = 0, jit_entries_ = 0, jit_fallbacks_ = 0;
        std::uint64_t last_retired_pc_ = 0, last_retired_pa_page_ = 0;
        std::uint16_t last_retired_pa_offset_ = 0, last_block_guest_end_ = 0;
        std::uint8_t last_retired_len_ = 0;
        std::uint64_t tlb_mem_version_ = 0;
        bool last_jit_valid_ = false;

        static constexpr bool is_memory_instruction(
            const frontend::riscv::decoded_instruction& d) noexcept {
            return d.length == 4 && (d.op == guest_op::load || d.op == guest_op::store);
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
            if (va_table_.lookup(pc0, mem_version, 0, pa_page, &cached_host)) {
                if (!va_table_.lookup(pc0, mem_version,
                                      static_cast<std::uint8_t>(va_table::execute),
                                      pa_page, &cached_host))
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
            if (va_table_.lookup(ea, version, 0, cached_pa, &cached_host)) {
                return va_table_.lookup(ea, version, need, cached_pa, &cached_host);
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
            if (!va_table_.lookup(va, vm_.mem().jit_version(),
                                  static_cast<std::uint8_t>(va_table::execute),
                                  pa_page, &host_page))
                return;
            const auto page_off = static_cast<std::size_t>(va & 0xfff);
            if (page_off > 4092)
                return; // cross-page fetch is left to the interpreter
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
                for (std::uint64_t i = 0; i < retired; ++i) {
                    ::cvm2::detail::reg::tick_cycle(vm_.regs());
                    ::cvm2::detail::reg::tick_instret(vm_.regs());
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

        trap_ptr fallback(std::uint64_t old_pc) {
            ++jit_fallbacks_;
            last_jit_valid_ = false;
            const std::uint64_t before = interpreter_retired();
            auto t = vm_.step();
            last_total_steps_ = interpreter_step_count(before, t);
            if (!t) last_retired_pc_ = old_pc;
            return t;
        }
    };

    template <class Backend, class... Ext>
    trap_ptr jit_step(jit_vm<Backend,Ext...>& m) { return m.jit_step(); }

} // namespace cvm2::jit
