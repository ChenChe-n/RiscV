#!/usr/bin/env bash
# QEMU 对照基准：与 cvm 跑同一段 RV32I 循环，量化两种 QEMU 执行模式的指令吞吐。
#
#   qemu-riscv32                  TCG 动态翻译（JIT），TB 之间链接
#   qemu-riscv32 -singlestep      每条指令一个 TB，不做链接，最接近解释执行
#
# 依赖 WSL 内的 riscv64-unknown-elf-gcc / objdump 与 qemu-riscv32/64。
# 用法：bash tests/benchmark/qemu_ref.sh

set -euo pipefail

TOTAL=100000000          # 总指令数，各程序按此换算迭代次数
RUNS=3                   # 每项取几轮的最好值
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${CVM_OUT_DIR:-$ROOT/out/benchmark/qemu-ref}

mkdir -p "$WORK"
cd "$WORK"

# ---------------------------------------------------------------- 生成程序

# gen <名字> <圈内 addi 条数>：循环体 = n 条 addi + 计数 + bnez
gen() {
    local name=$1 n=$2 iter
    iter=$(( TOTAL / (n + 2) ))
    {
        echo "    .text"
        echo "    .globl _start"
        echo "_start:"
        echo "    li    a0, $iter"
        echo "loop:"
        for ((i = 0; i < n; i++)); do
            echo "    addi  a1, a1, 1"
        done
        echo "    addi  a0, a0, -1"
        echo "    bnez  a0, loop"
        echo "    li    a7, 93"
        echo "    ecall"
    } > "$name.S"
}

# 空程序：用来扣除进程启动与 ELF 加载的固定开销
cat > nop.S <<'EOF'
    .text
    .globl _start
_start:
    li    a7, 93
    ecall
EOF

gen loop5 3    # 5 条/圈，分支占比 20%
gen loop10 8   # 10 条/圈，分支占比 10%

CC=${CROSS:-riscv64-unknown-elf-gcc}
for p in nop loop5 loop10; do
    "$CC" -march=rv32i -mabi=ilp32 -nostdlib -static -Wl,-Ttext=0x10000 \
        "$p.S" -o "$p.elf"
done

# ---------------------------------------------------------------- 计时

# timeit <命令...>：跑 RUNS 轮取最小值，输出毫秒
timeit() {
    local best=999999999 s e ms
    for ((r = 0; r < RUNS; r++)); do
        s=$(date +%s%N)
        "$@" > /dev/null 2>&1
        e=$(date +%s%N)
        ms=$(( (e - s) / 1000000 ))
        if ((ms < best)); then best=$ms; fi
    done
    echo "$best"
}

startup=$(timeit qemu-riscv32 ./nop.elf)

printf '%-24s %10s %10s %12s\n' '执行模式' '总耗时' '净耗时' 'ns/指令'
printf '%-24s %10s %10s %12s\n' '------------------------' '--------' '--------' '--------'

for prog in loop5 loop10; do
    for mode in jit singlestep; do
        if [[ $mode == singlestep ]]; then
            raw=$(timeit qemu-riscv32 -singlestep "./$prog.elf")
            label="singlestep ($prog)"
        else
            raw=$(timeit qemu-riscv32 "./$prog.elf")
            label="tcg-jit ($prog)"
        fi
        net=$(( raw - startup ))
        ns=$(awk -v n="$net" -v t="$TOTAL" 'BEGIN { printf "%.2f", n * 1e6 / t }')
        printf '%-24s %8s ms %8s ms %12s\n' "$label" "$raw" "$net" "$ns"
    done
done

printf '\n启动开销 %s ms（已从净耗时中扣除），总指令数 %s\n' "$startup" "$TOTAL"
