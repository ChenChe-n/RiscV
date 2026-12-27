#!/usr/bin/env bash
# 编译参数性能矩阵：同一份 flagbench.cpp 在不同 -O / -march / 编译器下编译运行。
# 在 WSL 内执行：bash tests/benchmark/flagbench.sh
# 先把全部配置编译完，再统一计时；3 遍正反序交替取最小，抵消频率漂移。
# 不加 -Werror：不同优化级别会启用不同的告警集合（如 -Wmaybe-uninitialized），
# 与本基准测的性能无关；告警仍会留在 .log 里。
#
# 判读要点（已用同批二进制重测 5 次 + 单项开关对照验证）：
#  - -O1 起热路径已收敛；-O2/-O3/-march/-mtune/-flto/-no-pie 之间 3~5% 的排序不稳定，
#    属于代码布局噪声，不能据此宣称某个开关提速。
#  - -O0 / -Os / -fno-inline 是数量级差异，主因是内联与跨函数常量传播；
#    给 -Os 补 -finline-functions 或对齐选项都救不回来。
#  - 取指微基准的 0.25 / 0.52 ns 是 1 / 2 个时钟周期的布局效应
#    （-O2 -fno-align-* 可复现 0.52），不是某个优化级别让取指慢一倍。
#  - -Ofast 会破坏 IEEE/fflags 语义，只能用于计时，不能用于差分正确性。
set -euo pipefail
cd "$(dirname "$0")/../.."

OUT=out/benchmark/flags
mkdir -p "$OUT"
rm -f "$OUT"/*.dat "$OUT"/summary.tsv

COMMON="-std=c++23 -Wall -Wextra -I include"

# 名称|编译器|额外参数（gcc-O2 是基线）
CONFIGS=(
    "gcc-O0|g++|-O0"
    "gcc-O1|g++|-O1"
    "gcc-O2|g++|-O2"
    "gcc-O3|g++|-O3"
    "gcc-Os|g++|-Os"
    "gcc-Ofast|g++|-Ofast"
    "gcc-O2-march|g++|-O2 -march=native"
    "gcc-O3-march|g++|-O3 -march=native"
    "gcc-O2-mtune|g++|-O2 -mtune=native"
    "gcc-O2-lto|g++|-O2 -flto"
    "gcc-O3-march-lto|g++|-O3 -march=native -flto"
    "gcc-O2-noinline|g++|-O2 -fno-inline"
    "gcc-O2-nopie|g++|-O2 -no-pie"
    "clang-O2|clang++|-O2"
    "clang-O3|clang++|-O3"
    "clang-O3-march|clang++|-O3 -march=native"
)

echo "=== 编译阶段（$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | xargs)）===" >&2
NAMES=()
for cfg in "${CONFIGS[@]}"; do
    IFS='|' read -r name cxx flags <<< "$cfg"
    t0=$(date +%s%N)
    if $cxx $COMMON $flags tests/benchmark/flagbench.cpp -o "$OUT/$name" > "$OUT/$name.log" 2>&1; then
        t1=$(date +%s%N)
        echo $(((t1 - t0) / 1000000)) > "$OUT/$name.compile_ms"
        size -A "$OUT/$name" | awk '$1==".text"{print $2}' > "$OUT/$name.text"
        NAMES+=("$name")
        printf "  %-20s %6s ms\n" "$name" "$(cat "$OUT/$name.compile_ms")" >&2
    else
        printf "  %-20s 编译失败（见 %s.log）\n" "$name" "$OUT" >&2
        tail -5 "$OUT/$name.log" >&2
    fi
done

run_one() {
    local name=$1 line
    if ! line=$("$OUT/$name"); then
        echo "  运行失败：$name" >&2
        return 0
    fi
    case "$line" in
        RESULT*) echo "${line#RESULT }" >> "$OUT/$name.dat" ;;
        *) echo "  运行异常：$name -> $line" >&2 ;;
    esac
}

echo "=== 计时阶段（3 遍，第 2 遍反序）===" >&2
for pass in 1 2 3; do
    if ((pass == 2)); then
        for ((i = ${#NAMES[@]} - 1; i >= 0; --i)); do run_one "${NAMES[i]}"; done
    else
        for name in "${NAMES[@]}"; do run_one "$name"; done
    fi
done

: > "$OUT/summary.tsv"
for name in "${NAMES[@]}"; do
    [[ -s "$OUT/$name.dat" ]] || continue
    mins=$(awk 'NR==1{for(j=1;j<=4;j++)m[j]=$j}
                {for(j=1;j<=4;j++)if($j<m[j])m[j]=$j}
                END{printf "%.4f %.4f %.4f %.4f",m[1],m[2],m[3],m[4]}' "$OUT/$name.dat")
    read -r a b c d <<< "$mins"
    printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\n" \
        "$name" "$a" "$b" "$c" "$d" "$(cat "$OUT/$name.text")" "$(cat "$OUT/$name.compile_ms")" \
        >> "$OUT/summary.tsv"
done

{
    echo
    echo "=== 编译参数性能矩阵（gcc 14.2 / clang 19.1，WSL）==="
    echo "整数 = RV32I 完整单步；浮点 = fadd.s 完整单步；取指/查表为微基准，单位 ns/op"
    echo "加速 = 基线 ns / 当前 ns（>1 更快）；绝对值只在本表内横比，不与其他 benchmark 直接比较"
    echo
    awk -F'\t' '
        NR==FNR { if ($1=="gcc-O2") { b1=$2; b2=$3 }; next }
        BEGIN   { printf "%-20s %8s %9s %9s %7s %9s %7s %9s %9s\n",
                         "配置", "编译ms", ".text KB", "整数ns", "加速", "浮点ns", "加速", "取指ns", "查表ns" }
                { printf "%-20s %8d %9.1f %9.3f %7.3f %9.3f %7.3f %9.3f %9.3f\n",
                         $1, $7, $6/1024, $2, (b1>0 ? b1/$2 : 0), $3, (b2>0 ? b2/$3 : 0), $4, $5 }
    ' "$OUT/summary.tsv" "$OUT/summary.tsv"
} | tee "$OUT/report.txt"
