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
	amo amo-clang vram vram-clang envtrap envtrap-clang priv priv-clang virtio virtio-clang \
	window window-clang mtime mtime-clang uart uart-clang plic plic-clang \
	rvtests bench bench-clang bench-fp bench-isa bench-flags bench-prime qemu-ref clean

all: test

# 差分测试：整数、压缩、CSR 一条条比编码与执行结果；浮点整段跑完再比结果区；
# gating 检查未启用的扩展是否真的零开销；amo 钉住 LR/SC 的保留与 AMO 的读改写；
# vram 钉住稀疏页、块映射与三种地址模式；envtrap 钉住 ECALL/EBREAK 的精确异常与 pc 归属；
# priv 钉住模式切换、陷入交付、CSR 权限、物理内存保护、MPRV 与定时器；
# virtio 钉住设备窗口、virtio-mmio 握手、split-ring 收发与外部中断交付；
# window 钉住多窗口的探测顺序、短路、未装配槽位、编译期布局与存储层闸门次序
# mtime 钉住平台时基走真实时间、CSR 的时基来源、客户机可写的比较值与定时器交付
# uart 钉住 ns16550 寄存器面、输出去向、接收溢出与中断线电平
# plic 钉住仲裁与认领、监督级 context 的端到端交付、msip 的置起与清除
test: difftest fptest gating amo vram envtrap priv virtio window mtime uart plic

test-clang: difftest-clang fptest-clang gating-clang amo-clang vram-clang envtrap-clang \
	priv-clang virtio-clang window-clang mtime-clang uart-clang plic-clang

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

# 原子扩展：保留语义（客户机写、宿主写、别名写）与九条读改写的宽度、对齐
amo:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/amo.cpp -o $(BUILD)/amo && \
		$(BUILD)/amo"

amo-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/amo.cpp -o $(BUILD)/amo-clang && \
		$(BUILD)/amo-clang"

# 内存分层：稀疏页、块映射、裸 / Sv32 / Sv39 三种模式共用同一份存储
vram:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/vram.cpp -o $(BUILD)/vram && \
		$(BUILD)/vram"

vram-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/vram.cpp -o $(BUILD)/vram-clang && \
		$(BUILD)/vram-clang"

# ECALL/EBREAK：异常停在陷入指令，恢复点由宿主自行写回 pc
envtrap:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/envtrap.cpp -o $(BUILD)/envtrap && \
		$(BUILD)/envtrap"

envtrap-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/envtrap.cpp -o $(BUILD)/envtrap-clang && \
		$(BUILD)/envtrap-clang"

# 特权架构：M / S / U 三级、陷入交付与委派、CSR 权限、PMP、MPRV、定时器
priv:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/priv.cpp -o $(BUILD)/priv && \
		$(BUILD)/priv"

priv-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/priv.cpp -o $(BUILD)/priv-clang && \
		$(BUILD)/priv-clang"

# virtio-blk：裸机驱动（gcc -O2）经设备窗口走完 modern split-ring 全程
virtio:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/virtio.cpp -o $(BUILD)/virtio-run && \
		$(BUILD)/virtio-run"

virtio-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/virtio.cpp -o $(BUILD)/virtio-clang && \
		$(BUILD)/virtio-clang"

# 多设备窗口：两台假设备验证定长槽位的探测、短路与布局表
window:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/window.cpp -o $(BUILD)/window && \
		$(BUILD)/window"

window-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/window.cpp -o $(BUILD)/window-clang && \
		$(BUILD)/window-clang"

# 平台时基：两个设备标签各自裁切，MMIO 时基取宿主单调时钟，
# CSR time 与定时器判定按清单换源，比较值客户机可写
mtime:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/mtime.cpp -o $(BUILD)/mtime && \
		$(BUILD)/mtime"

mtime-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/mtime.cpp -o $(BUILD)/mtime-clang && \
		$(BUILD)/mtime-clang"

# 串口：ns16550 兼容控制台的寄存器面与中断线
uart:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/uart.cpp -o $(BUILD)/uart && \
		$(BUILD)/uart"

uart-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/uart.cpp -o $(BUILD)/uart-clang && \
		$(BUILD)/uart-clang"

# 外部中断控制器：仲裁、认领、监督级交付与软件中断
plic:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/plic.cpp -o $(BUILD)/plic && \
		$(BUILD)/plic"

plic-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/plic.cpp -o $(BUILD)/plic-clang && \
		$(BUILD)/plic-clang"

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

# ISA 开关组合：同一段程序在多种配置下跑，量化裁切、压缩取指与计数器代价
bench-isa:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/isabench.cpp -o $(BUILD)/isabench && \
		$(BUILD)/isabench"

# 配置间对比：同一份裸机筛质数程序（gcc -O2）在 rv32i 与 rv64gc+usm 下各跑一遍，
# usm 再拆「裸地址」与「Sv39 四 KB 页」两行，把特权级代价与页表遍历代价拆开
bench-prime:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/primebench.cpp -o $(BUILD)/primebench-run && \
		$(BUILD)/primebench-run"

# 编译参数矩阵：-O / -march / -mtune / LTO / PIE 与 GCC、clang 的吞吐横比
bench-flags:
	$(WSL) "cd $(WSLDIR) && bash test/flagbench.sh"

# QEMU 对照：同一段 RV32I 循环分别跑 TCG JIT 与 -singlestep（近似解释执行）
qemu-ref:
	$(WSL) "cd $(WSLDIR) && bash test/qemu_ref.sh"

clean:
	$(WSL) "cd $(WSLDIR) && rm -rf $(BUILD)"
