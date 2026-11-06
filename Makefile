# 薄壳：真正的构建与用例编排都在 CMake/CTest 里，这里只留习惯入口。
#   make test            全部测试
#   make test FILTER=plic    按名字选（ctest -R）
#   make clean
WSL   := wsl.exe -e bash -lc
ROOT  := /mnt/$(shell echo '$(CURDIR)' | sed -E 's|^([A-Za-z]):/|\L\1/|')
BUILD := $(ROOT)/build-gcc

.PHONY: all test clean

all: test

test:
	$(WSL) "cmake -S $(ROOT) -B $(BUILD) -DCMAKE_BUILD_TYPE=Release >/dev/null && \
	        cmake --build $(BUILD) -j$$(nproc) >/dev/null && \
	        ctest --test-dir $(BUILD) --output-on-failure $(if $(FILTER),-R $(FILTER),)"

clean:
	$(WSL) "cmake -E rm -rf $(BUILD) $(ROOT)/.build $(ROOT)/tests/.build"
