# 差分测试：以 WSL 内的 riscv64-unknown-elf-gcc + qemu-riscv32/64 为基准
# 依赖：WSL 内可用 riscv64-unknown-elf-gcc、riscv64-unknown-elf-objdump、
#       qemu-riscv32、qemu-riscv64

CXX      ?= g++
CXXFLAGS ?= -std=c++23 -Wall -Wextra -Werror -I include
STRICT   := -Wconversion -Wsign-conversion -Wpedantic
BUILD    := test/.build

.PHONY: all test test-clang bench bench-clang clean

all: test

test: $(BUILD)/difftest
	cd test && ./.build/difftest

# clang 侧额外开启转换类告警
test-clang:
	@mkdir -p $(BUILD)
	clang++ $(CXXFLAGS) $(STRICT) test/difftest.cpp -o $(BUILD)/difftest-clang
	cd test && ./.build/difftest-clang

$(BUILD)/difftest: test/difftest.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $< -o $@

# 吞吐基准：性能测量必须在 -O2 下做
bench:
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -O2 test/bench.cpp -o $(BUILD)/bench
	$(BUILD)/bench

bench-clang:
	@mkdir -p $(BUILD)
	clang++ $(CXXFLAGS) -O2 test/bench.cpp -o $(BUILD)/bench-clang
	$(BUILD)/bench-clang

clean:
	rm -rf $(BUILD)
