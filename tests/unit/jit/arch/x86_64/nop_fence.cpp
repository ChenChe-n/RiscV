#include <cstdint>
#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"
namespace {
using cvm2test::check;
using base_jit = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i, cvm2::isa::c>;
using base_vm = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c>;
using fence_jit = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i, cvm2::isa::zifencei>;
using fence_vm = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::zifencei>;
using no_c_jit = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i>;
using no_c_vm = cvm2::vm<cvm2::isa::rv64i>;
constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
 return ((std::uint32_t(imm)&0xfff)<<20)|(rs1<<15)|(rd<<7)|0x13;
}
template<class M> void put32(M& m, std::uint64_t p, std::uint32_t w) { check(!m.mem().store(p,w), "put instruction"); }
template<class M> void put16(M& m, std::uint64_t p, std::uint16_t w) { check(!m.mem().store(p,w), "put compressed instruction"); }
}
CVMT_CASE(nop_fence_decode_and_execution) {
 using namespace cvm2::jit::frontend::riscv;
 constexpr std::uint16_t hints[]{0x0001,0x0005,0x001d,0x1001,0x107d};
 for (auto raw : hints) {
  auto d=decode(raw); check(d.jit_able && d.op==guest_op::addi && d.rd==0 && d.rs1==0 && d.imm==0, "C.NOP hint is canonical JIT no-op");
 }
 auto f=decode_for<cvm2::isa::rv64i>(0x0330000f); check(f.jit_able && f.op==guest_op::fence_barrier, "FENCE decodes JIT-able");
 auto fi_no=decode_for<cvm2::isa::rv64i>(0x0000100f); check(!fi_no.jit_able, "FENCE.I requires zifencei");
  auto fi_yes=decode_for<cvm2::isa::rv64i,cvm2::isa::zifencei>(0x0000100f); check(fi_yes.jit_able && fi_yes.op==guest_op::fence_barrier, "FENCE.I enabled with zifencei");
  check(!decode_for<cvm2::isa::rv64i>(0x0001).jit_able, "C.NOP requires the C extension");
  no_c_jit no_c(0x10000); no_c_vm no_c_ref(0x10000); put16(no_c,0x1000,0x0001); put16(no_c_ref,0x1000,0x0001); no_c.regs().pc=0x1000; no_c_ref.regs().pc=0x1000;
  auto trap_ref=no_c_ref.step(); auto trap_jit=no_c.step(); check(trap_ref!=nullptr && trap_jit!=nullptr, "C.NOP without C traps in interpreter and JIT VM");
  check(std::holds_alternative<cvm2::illegal_instruction>(*trap_ref) && std::holds_alternative<cvm2::illegal_instruction>(*trap_jit), "both C.NOP traps are illegal instructions");
  check(std::get<cvm2::illegal_instruction>(*trap_ref).inst==0x0001 && std::get<cvm2::illegal_instruction>(*trap_jit).inst==0x0001, "both traps retain the raw C.NOP encoding");
  check(trap_ref->index()==trap_jit->index() && no_c.pc()==no_c_ref.pc(), "C extension gating preserves trap and PC semantics");
 constexpr std::uint64_t start=0x1000;
 base_jit jit(0x10000); base_vm ref(0x10000);
 auto put=[&](std::uint64_t p,std::uint32_t w){put32(jit,p,w);put32(ref,p,w);};
 put(start, addi(8,0,3)); put16(jit,start+4,0x0001); put16(ref,start+4,0x0001);
 put(start+6, addi(9,8,5)); put(start+10, 0x0330000f); put(start+14, addi(10,9,2));
 put(start+18, 0x00000063);
 jit.regs().pc=start; ref.regs().pc=start;
 for(unsigned i=0;i<6;i++){check(!ref.step(),"reference step");check(!jit.step(),"candidate step");check(ref.pc()==jit.pc(),"pc matches");for(unsigned r=0;r<32;r++)check(ref.regs().x.x[r]==jit.regs().x.x[r],"register matches");}
  check(jit.jit_fallbacks()==0,"NOP and FENCE stay in native translated code");
  check(jit.instructions_translated()==6,"NOP and FENCE included in block");
  constexpr std::uint32_t fences[]{0x0000000f,0x0330000f,0x0310000f,0x0ff0000f,0x0100000f};
  for (auto raw : fences) {
   base_jit fj(0x10000); base_vm fr(0x10000); put32(fj,0x5000,raw); put32(fr,0x5000,raw);
   fj.regs().pc=0x5000; fr.regs().pc=0x5000;
   check(!fr.step() && !fj.step(),"FENCE variant executes");
   check(fj.pc()==fr.pc() && fj.instructions_translated()==1 && fj.jit_fallbacks()==0,
         "FENCE variant remains in native code with matching PC");
  }
  base_jit page(0x10000); put16(page,0x2ffe,0x0001); page.regs().pc=0x2ffe; check(!page.jit_step(),"page-end c.nop executes"); check(page.jit_fallbacks()==0 && page.last_steps()==1,"page-end c.nop retires natively");
  fence_jit fj(0x10000); fence_vm fr(0x10000); put32(fj,0x4000,0x0000100f); put32(fr,0x4000,0x0000100f); fj.regs().pc=0x4000; fr.regs().pc=0x4000; check(!fr.step(),"reference FENCE.I"); check(!fj.step(),"JIT FENCE.I"); check(fj.pc()==fr.pc() && fj.jit_fallbacks()==0,"enabled FENCE.I remains native");
  no_c_jit fni(0x10000); no_c_vm fni_ref(0x10000); put32(fni,0x4100,0x0000100f); put32(fni_ref,0x4100,0x0000100f);
  fni.regs().pc=0x4100; fni_ref.regs().pc=0x4100; auto fni_trap_ref=fni_ref.step(); auto fni_trap=fni.step();
  check(fni_trap_ref!=nullptr && fni_trap!=nullptr &&
            std::holds_alternative<cvm2::illegal_instruction>(*fni_trap_ref) &&
            std::holds_alternative<cvm2::illegal_instruction>(*fni_trap),
        "FENCE.I without zifencei traps as illegal in both VMs");
  check(std::get<cvm2::illegal_instruction>(*fni_trap_ref).inst==0x0000100f &&
            std::get<cvm2::illegal_instruction>(*fni_trap).inst==0x0000100f &&
            fni.pc()==fni_ref.pc(),"gated FENCE.I preserves raw trap and PC");
  base_jit smc(0x10000); base_vm smc_ref(0x10000);
  put16(smc,0x6000,0x0001); put16(smc_ref,0x6000,0x0001);
  put32(smc,0x6002,addi(5,0,1)); put32(smc_ref,0x6002,addi(5,0,1));
  smc.regs().pc=0x6000; smc_ref.regs().pc=0x6000;
  check(!smc_ref.step() && !smc.step(),"warm block containing C.NOP executes");
  check(!smc_ref.step() && !smc.step() && smc.regs().x.x[5]==1,"warm block executes following instruction");
  put32(smc,0x6002,addi(5,0,7)); put32(smc_ref,0x6002,addi(5,0,7));
  smc.regs().pc=0x6002; smc_ref.regs().pc=0x6002;
  check(!smc_ref.step() && !smc.step(),"rewritten code re-executes after invalidation");
  check(smc.regs().x.x[5]==7 && smc.regs().x.x[5]==smc_ref.regs().x.x[5],"C.NOP region store invalidation exposes new code");
}
int main(int argc,char**argv){return cvm2test::main_all(argc,argv);}
