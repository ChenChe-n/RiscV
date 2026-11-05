#!/bin/bash
# 用 qemu 取一份物理内存快照，作为 cvm 的比对基准。
#
# 流程：qemu 以 -S 启动（暂停在复位向量）→ gdb 连 gdbstub → 在 test_end 下断点
# → continue 到测试结束 → monitor pmemsave 导出 [base, base+size) → 退出。
#
# test_end 由 test/rvtests/env/riscv_test.h 定义，是测试末尾的死循环，
# cvm 侧同样以 pc == test_end 作为停靠点，两侧停在同一处才好逐字节比内存。
#
# 用法：qemu_dump.sh <elf> <dump> <base> <size> <port> <arch>
#   arch 取 riscv32 / riscv64
set -euo pipefail

elf=$1
dump=$2
base=$3
size=$4
port=$5
arch=$6

case $arch in
    riscv32) gdb_arch=riscv:rv32 ;;
    riscv64) gdb_arch=riscv:rv64 ;;
    *) echo "unknown arch: $arch" >&2; exit 2 ;;
esac

qemu-system-"$arch" -M virt -m 32M -bios none -kernel "$elf" \
    -display none -serial null -monitor none \
    -S -gdb tcp:127.0.0.1:"$port" &
qpid=$!
trap 'kill $qpid 2>/dev/null || true' EXIT

# 等 gdbstub 起来
for _ in $(seq 1 200); do
    if (exec 3<>/dev/tcp/127.0.0.1/"$port") 2>/dev/null; then
        exec 3>&- 3<&-
        break
    fi
    sleep 0.01
done

rm -f "$dump"
# 正常用例亚秒级就到 test_end；到不了的就是挂住，20 秒足够定位，
# 并行跑时一个挂住用例只拖住一个 worker
out=$(timeout -k 5 20 gdb-multiarch -q -batch "$elf" \
    -ex "set architecture $gdb_arch" \
    -ex "target remote 127.0.0.1:$port" \
    -ex "break test_end" \
    -ex "continue" \
    -ex "p/x (unsigned long)\$gp" \
    -ex "monitor pmemsave $base $size $dump" \
    -ex "monitor quit" 2>&1) || true

[ -s "$dump" ] || { echo "pmemsave 未产出 $dump" >&2; exit 1; }

# gdb 的 p 输出形如 "$1 = 0x1"，把 TESTNUM 落到 dump 旁边
printf '%s\n' "$out" | sed -n 's/^\$1 = //p' | head -1 >"$dump.gp"
