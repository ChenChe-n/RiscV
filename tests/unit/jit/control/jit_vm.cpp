#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using tag = cvm2::isa::rv64i;
    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, tag>;
    using vm = cvm2::vm<tag>;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1<<15) | (rd<<7) | 0x13;
    }
    constexpr std::uint32_t op(unsigned rd,unsigned rs1,unsigned rs2,unsigned f3,unsigned f7=0) {
        return (f7<<25)|(rs2<<20)|(rs1<<15)|(f3<<12)|(rd<<7)|0x33;
    }
    constexpr std::uint32_t op_imm(unsigned rd,unsigned rs1,unsigned f3,int imm) {
        return ((std::uint32_t(imm)&0xfff)<<20)|(rs1<<15)|(f3<<12)|(rd<<7)|0x13;
    }
    constexpr std::uint32_t lui(unsigned rd, std::uint32_t imm20) { return (imm20<<12)|(rd<<7)|0x37; }
    constexpr std::uint32_t auipc(unsigned rd, std::uint32_t imm20) { return (imm20<<12)|(rd<<7)|0x17; }
    constexpr std::uint32_t load(unsigned rd,unsigned rs1,int imm,unsigned f3=3) {
        return ((std::uint32_t(imm)&0xfff)<<20)|(rs1<<15)|(f3<<12)|(rd<<7)|0x03;
    }
    constexpr std::uint32_t store(unsigned rs2,unsigned rs1,int imm,unsigned f3=3) {
        const auto v=std::uint32_t(imm)&0xfff;
        return ((v>>5)<<25)|(rs2<<20)|(rs1<<15)|(f3<<12)|((v&31)<<7)|0x23;
    }

    template<class M>
    void load_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i=0;i<words.size();++i)
            check(!m.mem().store(pc+i*4, words[i]), "store test instruction");
    }
    void fill_alu(vm& m, std::uint64_t pc) {
        load_program(m,pc,{
            addi(1,0,-3), addi(2,0,11), op(3,1,2,0), op(4,2,1,0,0x20),
            op(5,1,2,7), op(6,1,2,6), op(7,1,2,4), op(8,2,1,2),
            op(9,2,1,3), op(10,2,1,5), lui(11,0xabcde), auipc(12,1),
            addi(13,0,1), addi(14,0,-1), op(15,13,14,2), op(16,13,14,3),
            addi(17,14,1), addi(18,17,63), addi(19,17,1), addi(20,17,1),
            op_imm(21,1,2,0), op_imm(22,1,3,-1), op_imm(23,1,7,7), op_imm(24,1,6,0x55),
            op_imm(25,1,4,-1), op_imm(26,2,1,63), op_imm(27,2,5,1), op_imm(28,1,5,0x401),
            0x00000063
        });
    }
    void fill_alu(jvm& m, std::uint64_t pc) {
        load_program(m,pc,{
            addi(1,0,-3), addi(2,0,11), op(3,1,2,0), op(4,2,1,0,0x20),
            op(5,1,2,7), op(6,1,2,6), op(7,1,2,4), op(8,2,1,2),
            op(9,2,1,3), op(10,2,1,5), lui(11,0xabcde), auipc(12,1),
            addi(13,0,1), addi(14,0,-1), op(15,13,14,2), op(16,13,14,3),
            addi(17,14,1), addi(18,17,63), addi(19,17,1), addi(20,17,1),
            op_imm(21,1,2,0), op_imm(22,1,3,-1), op_imm(23,1,7,7), op_imm(24,1,6,0x55),
            op_imm(25,1,4,-1), op_imm(26,2,1,63), op_imm(27,2,5,1), op_imm(28,1,5,0x401),
            0x00000063
        });
    }
}

CVMT_CASE(jit_vm_rv64i_values_and_fallback) {
    constexpr std::uint64_t start=0x1000, stop=start+28*4;
    vm ref(0x10000); jvm jit(0x10000);
    fill_alu(ref,start); fill_alu(jit,start);
    ref.regs().pc=jit.regs().pc=start;
    for (unsigned i=0;i<28;++i) { check(!ref.step(),"interpreter ALU step"); check(!jit.step(),"JIT warm-up step"); }
    // The translated block now has twenty-eight instructions. Re-enter at the start.
    jit.regs().pc=start;
    check(!jit.jit_step(),"cached block execution");
    check(jit.last_steps()==28,"one entry executes the full translated suffix");
    check(jit.blocks_created()==1,"one contiguous physical page block");
    check(jit.instructions_translated()>=28,"all ALU instructions translated");
    check(jit.regs().pc==stop,"JIT next pc points at terminating branch");
    const auto fallbacks_before_branch=jit.jit_fallbacks();
    check(!jit.step(),"branch executes in the native JIT path");
    check(jit.jit_fallbacks()==fallbacks_before_branch,"native branch does not use interpreter fallback");
    for (unsigned i=0;i<32;++i) check(ref.regs().x.x[i]==jit.regs().x.x[i],"register equivalence");
    check(ref.regs().pc==start+28*4,"interpreter pc after ALU sequence");
}

CVMT_CASE(jit_vm_middle_entry_and_relocation) {
    constexpr std::uint64_t start=0x2000;
    vm ref(0x20000); jvm jit(0x20000);
    std::vector<std::uint32_t> words;
    for(unsigned i=1;i<=48;++i) words.push_back(addi((i%31)+1,0,int(i)));
    words.push_back(0x00000063);
    load_program(ref,start,words); load_program(jit,start,words);
    ref.regs().pc=jit.regs().pc=start;
    for(unsigned i=0;i<48;++i) { check(!ref.step(),"reference straight-line step"); check(!jit.step(),"JIT lazy append step"); }
    check(jit.blocks_created()==1,"lazy append keeps a single block");
    check(jit.instructions_translated()==48,"all straight-line instructions translated");
    jit.regs().pc=start+20*4;
    check(!jit.jit_step(),"middle entry runs translated suffix");
    check(jit.last_steps()==28,"middle entry retires only remaining instructions");
    check(jit.pc()==start+48*4,"middle entry exits at block end");
    jit.regs().pc=start;
    check(!jit.jit_step(),"relocated block still executes");
    check(jit.last_steps()==48,"relocated block entry table remains usable");
    jit.invalidate_write(start+10*4,4);
    jit.regs().pc=start;
    check(!jit.jit_step(),"invalidated code is translated again");
    check(jit.blocks_created()==2,"intersecting write invalidates the whole block");
}

CVMT_CASE(jit_vm_load_store_inline) {
    // Store/load go through the JIT TLB fast path, but the data page (0x1800) is
    // first touched by this store's TLB miss: the block exits to the interpreter
    // for exactly that store. That internal fallback breaks append contiguity, so
    // the following load starts a second block. Pure interpreter fallbacks
    // (jit_fallbacks()) are still zero; the branch is never reached here.
    constexpr std::uint64_t start=0x3000;
    const std::vector<std::uint32_t> p={lui(1,2),addi(1,1,-0x800),addi(2,0,42),store(2,1,0),load(3,1,0),0x00000063};
    vm ref(0x20000); jvm jit(0x20000);
    load_program(ref,start,p); load_program(jit,start,p);
    ref.regs().pc=jit.regs().pc=start;
    for(unsigned i=0;i<5;++i) { check(!ref.step(),"interpreter step"); check(!jit.step(),"JIT or fallback step"); }
    check(jit.regs().x.x[3]==42,"load result after JIT-inline store/load");
    check(jit.jit_fallbacks()==0,"a TLB-miss store fallback is not a pure interpreter fallback");
    check(jit.instructions_translated()>=5,"load and store are admitted into the block");
    check(jit.blocks_created()>=2,"the non-resident data page splits store and load into two blocks");
    std::uint32_t stored=0;
    check(!jit.mem().read(0x1800,&stored,4),"data written by the JIT store is readable");
    check(stored==42,"JIT store wrote the expected value to RAM");
    check(ref.regs().x.x[3]==jit.regs().x.x[3],"inline JIT load matches interpreter");
}

CVMT_CASE(jit_vm_zero_register_and_fallback_last_steps) {
    constexpr std::uint64_t start=0x4000;
    jvm jit(0x10000);
    load_program(jit,start,{addi(0,0,123),addi(1,0,7),0x00000063});
    jit.regs().pc=start;
    check(!jit.step(),"first JIT instruction retires");
    check(jit.regs().x.x[0]==0,"writes to x0 are ignored");
    check(jit.last_steps()==1,"first JIT call reports one retired instruction");
    check(!jit.step(),"second JIT instruction retires");
    check(jit.last_steps()==1,"interior entry reports its remaining instruction");
    jit.regs().pc=start;
    check(!jit.step(),"cached block re-entry retires both instructions");
    check(jit.last_steps()==2,"block re-entry reports both translated instructions");
    check(!jit.step(),"branch executes in native JIT code");
    check(jit.last_steps()==1,"native branch reports its JIT retirement");
    check(jit.last_total_steps()==1,"native branch needs no interpreter step");
    check(jit.pc()==start+8,"fallback executes exactly the branch");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
