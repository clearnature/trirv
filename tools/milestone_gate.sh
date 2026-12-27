#!/bin/sh
# 里程碑验收矩阵（Tier 2 全量之外的独占重活）——稳定入口（2026-12-27，L1a-3 同批）。
#
# 覆盖「突击收口/里程碑」的四类重验证，串行执行（互斥使用 tmp/l3 与自编译产物，
# 禁止与其他 VM 重套件并发）：
#   step 1  C2 毒化比（TRV_PA_SELF_COMPILE=1 w41d_phase_arena：两遍 cc.c 自编译
#           步数 + 毒化比 ≤1.25 + 三份产物逐字节——判据由套件内建机检）
#   step 2  hermetic L3 固定点（TRV_L3_HERMETIC=1 selfhost_l3：stage1 ≡ stage2）
#   step 3  selfhost_heap（峰值 <31% 预警线，33% 为硬停）
#   step 4  锁组：unsafe_block_lock(+--red) / selfhost_std_lock / cc_param_count / tier0_lock
#
# 用法：sh tools/milestone_gate.sh [标签]
#   日志：tmp/milestone/<标签>-<日期>/stepN-*.log；摘要：summary.txt
#   任一步骤 rc != 0 → 最后一步汇总 non-zero 退出（红线索引在 summary）。
#   超时：step1/step2 单步 3600s（本机 VM ~50-60 MIPS，单次 cc.c 自编译 ~20min，
#         毒化开+关两遍 + C1 合计 ~45min；若机器更快可下调）。
set -u
cd "$(dirname "$0")/.."
TAG=${1:-milestone}
DATE=$(date +%Y%m%d-%H%M%S)
LOGDIR="tmp/milestone/$TAG-$DATE"
mkdir -p "$LOGDIR"

fail=0
step=0
summary="$LOGDIR/summary.txt"
: > "$summary"

run_step() {
    step=$((step+1))
    name=$1; shift
    echo "== [$DATE] step$step: $name"
    if "$@" > "$LOGDIR/step$step-$name.log" 2>&1; then
        echo "  PASS $name（日志 $LOGDIR/step$step-$name.log）"
        echo "PASS $name" >> "$summary"
    else
        echo "  FAIL $name（日志 $LOGDIR/step$step-$name.log）"
        echo "FAIL $name" >> "$summary"
        fail=$((fail+1))
    fi
}

# step1：C2 毒化比（套件内建判据：两遍自编译步数、毒化比 ≤1.25、三份产物逐字节）
run_step "c2-poison-ratio" env TRV_PA_SELF_COMPILE=1 python3 tests/w41d_phase_arena.py

# step2：hermetic L3 固定点（stage1 ≡ stage2）
run_step "l3-hermetic" env TRV_L3_HERMETIC=1 python3 tests/selfhost_l3.py

# step3：自举堆峰值（套件 17/0；本脚本另做 <31% 预警线机检）
if python3 tests/selfhost_heap.py > "$LOGDIR/step3-selfhost_heap.log" 2>&1; then
    peak=$(grep -oE '峰值 [0-9]+ / 容量 [0-9]+ tryte = [0-9.]+%' \
        "$LOGDIR/step3-selfhost_heap.log" | tail -1 | grep -oE '[0-9.]+%$' | tr -d '%')
    echo "  PASS selfhost_heap（峰值 ${peak:-?}%）"
    echo "PASS selfhost_heap 峰值=${peak:-?}%" >> "$summary"
    case "${peak:-99}" in
        *[!.0-9]*) echo "  WARN 峰值解析失败";;
        *) if awk "BEGIN{exit !($peak >= 31)}"; then
               echo "  FAIL 堆峰值 $peak% ≥ 31% 预警线"
               echo "FAIL heap>=31% 峰值=$peak%" >> "$summary"; fail=$((fail+1))
           fi;;
    esac
else
    echo "  FAIL selfhost_heap"
    echo "FAIL selfhost_heap" >> "$summary"; fail=$((fail+1))
fi

# step4：锁组（每条独立 rc）
for lock in unsafe_block_lock selfhost_std_lock cc_param_count tier0_lock; do
    run_step "lock-$lock" python3 "tests/$lock.py"
done
# --red 自证（unsafe / tier 契约）
run_step "lock-unsafe-red" python3 tests/unsafe_block_lock.py --red
run_step "lock-tier-red" python3 tests/tier0_lock.py --red

echo "== 里程碑验收矩阵完成：$fail 项 FAIL（日志 $LOGDIR）"
cat "$summary"
[ $fail -eq 0 ]
