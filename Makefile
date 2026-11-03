# 差分测试：以 WSL 内的 riscv64-unknown-elf-gcc + qemu-riscv32/64 为基准
# 依赖：WSL 内可用 riscv64-unknown-elf-gcc、riscv64-unknown-elf-objdump、
#       qemu-riscv32、qemu-riscv64

CXX      ?= g++
CXXFLAGS ?= -std=c++23 -Wall -Wextra -Werror -I include
STRICT   := -Wconversion -Wsign-conversion -Wpedantic
BUILD    := test/.build

.PHONY: all test test-clang clean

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

clean:
	rm -rf $(BUILD)
