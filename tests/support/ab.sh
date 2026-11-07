#!/bin/bash
# 交替 A/B 基准：同一批里配对跑两个二进制，报配对差值。
#
# 为什么要配对：这台机器上同一份二进制单次运行之间能抖 40%（裸地址档见过
# 5.2 秒与 7.2 秒），两组各自取中位也压不住。配对跑把两边对齐到同一轮里，
# 统计量用「每轮差值的中位」——两组中位之差会把「同轮同环境」这层信息丢掉。
#
# 两条必须守的规矩：
#   · 顺序交替。同一对二进制自检时后跑的那个会稳定慢 1~2%，固定先后就把它
#     算成了改动效果。
#   · 自检。改动之前先拿同一对二进制跑一遍：差值范围必须跨 0，否则工具本身
#     有偏差，后面所有判读都不作数。
#
# 用法：
#   ab.sh <基准二进制> <候选二进制> [轮数] [输出过滤正则] [取值列] [越大越好]
# 例：
#   ab.sh /tmp/pb_base /tmp/pb_new 8 'Sv39'          # 秒列，越小越好
#   ab.sh /tmp/mb_base /tmp/mb_new 6 '+串口' 2 1     # Mops 列，越大越好
cd "$(dirname "$0")/../.." || exit 1

BASE=$1
NEW=$2
ROUNDS=${3:-8}
FILTER=${4:-Sv39}
COLS=${5:-4}
MORE=${6:-0}

[ -x "$BASE" ] || { echo "找不到 $BASE"; exit 2; }
[ -x "$NEW" ] || { echo "找不到 $NEW"; exit 2; }

# 绑核：迁移会让 L1/L2 全冷，单轮里就够造成几个百分点。
# 有 taskset 就绑到最后一个核，没有就照跑
LAST=$(( $(nproc) - 1 ))
PIN=""
command -v taskset >/dev/null && PIN="taskset -c $LAST"

# 取过滤行的指定列（基准程序的列：名称 指令数 秒 Mop/s ns/op 相对）
pick() {
    $PIN "$1" 2>/dev/null | grep -- "$FILTER" | head -1 | awk -v c="$COLS" '{print $c}'
}

median() {
    printf '%s\n' "$@" | sort -g | awk '{a[NR] = $1} END {print a[int((NR + 1) / 2)]}'
}

vals_b=()
vals_n=()
diffs=()
for i in $(seq 1 "$ROUNDS"); do
    if [ $((i % 2)) -eq 0 ]; then
        n=$(pick "$NEW")
        b=$(pick "$BASE")
        order="候选先"
    else
        b=$(pick "$BASE")
        n=$(pick "$NEW")
        order="基准先"
    fi
    [ -z "$b" ] && b=$(pick "$BASE")
    [ -z "$n" ] && n=$(pick "$NEW")
    vals_b+=("$b")
    vals_n+=("$n")
    # 差值按「正数 = 候选更好」定义：越小越好的列取 基准−候选，反之取反
    if [ "$MORE" = "1" ]; then
        d=$(awk -v b="$b" -v n="$n" 'BEGIN {print n - b}')
    else
        d=$(awk -v b="$b" -v n="$n" 'BEGIN {print b - n}')
    fi
    diffs+=("$d")
    awk -v b="$b" -v n="$n" -v d="$d" -v i="$i" -v o="$order" 'BEGIN {
        if (b == "" || n == "") { printf "轮%-2d  取数失败\n", i; exit }
        printf "轮%-2d（%s）  基准 %s  候选 %s  %+.2f%%\n", i, o, b, n, d / b * 100
    }'
done

mb=$(median "${vals_b[@]}")
md=$(median "${diffs[@]}")
lo=$(printf '%s\n' "${diffs[@]}" | sort -g | head -1)
hi=$(printf '%s\n' "${diffs[@]}" | sort -g | tail -1)
if [ "$MORE" = "1" ]; then
    CMP='$2 > $1'
else
    CMP='$2 < $1'
fi
w=$(paste <(printf '%s\n' "${vals_b[@]}") <(printf '%s\n' "${vals_n[@]}") |
    awk "$CMP {n++} END {print n + 0}")
l=$(paste <(printf '%s\n' "${vals_b[@]}") <(printf '%s\n' "${vals_n[@]}") |
    awk "!($CMP) && \$2 != \$1 {n++} END {print n + 0}")

awk -v b="$mb" -v d="$md" -v lo="$lo" -v hi="$hi" -v w="$w" -v l="$l" -v r="$ROUNDS" 'BEGIN {
    printf "\n配对差值中位 %+.3f 秒（范围 %+.3f ~ %+.3f），占基准 %+.2f%%\n", d, lo, hi, d / b * 100
    printf "候选更快 %d 轮 / 更慢 %d 轮（共 %d）\n", w, l, r
    printf "判读：差值范围整体落在 0 同一侧、中位超过基准 2%%，才算改变\n"
}'
