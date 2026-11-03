# 全部测试在 WSL 内执行：cvm 与 qemu 同环境，跨环境差异归零。
# 依赖 WSL 内：g++（C++23）、clang++（可选，仅严格告警）、
#              riscv64-unknown-elf-gcc、riscv64-unknown-elf-objdump、
#              qemu-riscv32、qemu-riscv64

CXXFLAGS := -std=c++23 -Wall -Wextra -Werror -I include
STRICT   := -Wconversion -Wsign-conversion -Wpedantic
BUILD    := test/.build

# D:/mcmod/cvm -> /mnt/d/mcmod/cvm，供 WSL 使用
WSLDIR := /mnt/$(shell echo '$(CURDIR)' | sed -E 's|^([A-Za-z]):/|\L\1/|')
WSL    := wsl.exe -e bash -lc

.PHONY: all test test-clang bench bench-clang qemu-ref clean

all: test

test:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) test/difftest.cpp -o $(BUILD)/difftest && \
		cd test && ./.build/difftest"

# clang 侧额外开启转换类告警
test-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) $(STRICT) test/difftest.cpp -o $(BUILD)/difftest-clang && \
		cd test && ./.build/difftest-clang"

# 吞吐基准：性能测量必须在 -O2 下做
bench:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		g++ $(CXXFLAGS) -O2 test/bench.cpp -o $(BUILD)/bench && \
		$(BUILD)/bench"

bench-clang:
	$(WSL) "cd $(WSLDIR) && mkdir -p $(BUILD) && \
		clang++ $(CXXFLAGS) -O2 test/bench.cpp -o $(BUILD)/bench-clang && \
		$(BUILD)/bench-clang"

# QEMU 对照：同一段 RV32I 循环分别跑 TCG JIT 与 -singlestep（近似解释执行）
qemu-ref:
	$(WSL) "cd $(WSLDIR) && bash test/qemu_ref.sh"

clean:
	$(WSL) "cd $(WSLDIR) && rm -rf $(BUILD)"
