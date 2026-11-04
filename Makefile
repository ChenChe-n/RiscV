# 全部测试在 WSL 内执行：cvm 与 qemu 同环境，跨环境差异归零。
# 依赖 WSL 内：g++（C++23）、clang++（可选，仅严格告警）、
#              riscv64-unknown-elf-gcc、riscv64-unknown-elf-objdump、
#              qemu-riscv32、qemu-riscv64
# 另需（仅 rvtests）：qemu-system-riscv32/64、gdb-multiarch，
#              以及 riscv-tests 仓库（默认 ~/tools/riscv-tests，可用 RISCV_TESTS 覆盖）

CXXFLAGS := -std=c++23 -Wall -Wextra -Werror -I include
STRICT   := -Wconversion -Wsign-conversion -Wpedantic
BUILD    := test/.build

# D:/mcmod/cvm -> /mnt/d/mcmod/cvm，供 WSL 使用
WSLDIR := /mnt/$(shell echo '$(CURDIR)' | sed -E 's|^([A-Za-z]):/|\L\1/|')
WSL    := wsl.exe -e bash -lc

.PHONY: all test test-clang difftest difftest-clang fptest fptest-clang gating gating-clang \
	amo amo-clang multihart multihart-clang envtrap envtrap-clang \
	rvtests bench bench-clang bench-fp bench-isa bench-flags qemu-ref clean

all: test

# 差分测试：整数、压缩、CSR 一条条比编码与执行结果；浮点整段跑完再比结果区；
# gating 检查未启用的扩展是否真的零开销；amo 钉住 LR/SC 的保留与 AMO 的读改写；
# multihart 钉住多 CPU 的状态契约；envtrap 钉住 ECALL/EBREAK 的精确异常与 pc 归属
test: difftest fptest gating amo multihart envtrap

test-clang: difftest-clang fptest-clang gating-clang amo-clang multihart-clang envtrap-clang

difftest:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/difftest.cpp -o $(BUILD)/difftest && \
		cd test && ./.build/difftest"

fptest:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/fptest.cpp -o $(BUILD)/fptest && \
		cd test && ./.build/fptest"

# 编译期裁切：未启用的扩展不应留下寄存器、表结构或取指流程
gating:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/gating.cpp -o $(BUILD)/gating && \
		$(BUILD)/gating"

# clang 侧额外开启转换类告警
difftest-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/difftest.cpp -o $(BUILD)/difftest-clang && \
		cd test && ./.build/difftest-clang"

fptest-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/fptest.cpp -o $(BUILD)/fptest-clang && \
		cd test && ./.build/fptest-clang"

gating-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/gating.cpp -o $(BUILD)/gating-clang && \
		$(BUILD)/gating-clang"

# A 扩展：两个 hart 共享同一份 vram/vio，覆盖跨 hart 写、ABA、伪共享与对齐
amo:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/amo.cpp -o $(BUILD)/amo && \
		$(BUILD)/amo"

amo-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/amo.cpp -o $(BUILD)/amo-clang && \
		$(BUILD)/amo-clang"

# ECALL/EBREAK：异常停在陷入指令，恢复点由宿主自行写回 pc
envtrap:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/envtrap.cpp -o $(BUILD)/envtrap && \
		$(BUILD)/envtrap"

envtrap-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/envtrap.cpp -o $(BUILD)/envtrap-clang && \
		$(BUILD)/envtrap-clang"

# 多 hart：前段交错与双线程隔离，后段用 basic_vm<N> 跑真并行（LR/SC 独占区、
# AMO 读改写、自旋锁）与串行轮转对照；-pthread 供 std::thread
multihart:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -pthread test/multihart.cpp -o $(BUILD)/multihart && \
		$(BUILD)/multihart"

multihart-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) -pthread test/multihart.cpp -o $(BUILD)/multihart-clang && \
		$(BUILD)/multihart-clang"

# riscv-tests 差分：上游测试套件分别交给 cvm 与 qemu 执行，
# 都停在 test_end 之后逐字节比对物理内存；SUITE=rv32ui 可只跑一组
rvtests:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/rvtests.cpp -o $(BUILD)/rvtests && \
		$(BUILD)/rvtests $(SUITE)"

# 吞吐基准：性能测量必须在 -O2 下做
bench:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/bench.cpp -o $(BUILD)/bench && \
		$(BUILD)/bench"

bench-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) -O2 test/bench.cpp -o $(BUILD)/bench-clang && \
		$(BUILD)/bench-clang"

# 浮点吞吐：F/D 单步成本，外加 fenv 这一固定开销的单独计量
bench-fp:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/fpbench.cpp -o $(BUILD)/fpbench && \
		$(BUILD)/fpbench"

# ISA 开关组合：同一段程序在 17 种配置下跑，量化裁切、C 取指与计数器代价
bench-isa:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/isabench.cpp -o $(BUILD)/isabench && \
		$(BUILD)/isabench"

# 编译参数矩阵：-O / -march / -mtune / LTO / PIE 与 GCC、clang 的吞吐横比
bench-flags:
	$(WSL) "cd $(WSLDIR) && bash test/flagbench.sh"

# QEMU 对照：同一段 RV32I 循环分别跑 TCG JIT 与 -singlestep（近似解释执行）
qemu-ref:
	$(WSL) "cd $(WSLDIR) && bash test/qemu_ref.sh"

clean:
	$(WSL) "cd $(WSLDIR) && rm -rf $(BUILD)"
