#!/bin/bash
# lower_diff.sh —— 0.1.6 lower 字节恒等差分（L1 主武器）。
# 逐语料：transpiler.py（Python 原型）vs tricpp（C 移植）产物 C 逐字节比对。
# 用法：tools/lower_diff.sh [tag …]     无参数=全部正例语料（当前版本未覆盖项=FAIL）
set -e
cd "$(dirname "$0")/.."

mkdir -p tmp/lower_diff tmp/bin
gcc -std=gnu11 -O2 -I cpp/c -I cc -o tmp/bin/tricpp cpp/c/*.c cc/type.c cc/arena.c

PASS=0; FAIL=0; SKIP=0
if [ $# -gt 0 ]; then
    FILES=""
    for t in "$@"; do FILES="$FILES cpp/tests/${t}.cpp"; done
else
    FILES=$(ls cpp/tests/*.cpp)
fi

for f in $FILES; do
    tag=$(basename "$f" .cpp)
    if ! python3 cpp/transpiler.py "$f" "tmp/lower_diff/${tag}_py.c" >/dev/null 2>&1; then
        SKIP=$((SKIP+1)); continue                # REJECT 语料（0.1.7 对齐）
    fi
    if ! tmp/bin/tricpp "$f" "tmp/lower_diff/${tag}_c.c" >/dev/null 2>&1; then
        echo "FAIL [$tag] tricpp 转译失败"
        FAIL=$((FAIL+1)); continue
    fi
    if diff -q "tmp/lower_diff/${tag}_py.c" "tmp/lower_diff/${tag}_c.c" >/dev/null; then
        PASS=$((PASS+1))
    else
        echo "FAIL [$tag] 字节差异 $(diff "tmp/lower_diff/${tag}_py.c" "tmp/lower_diff/${tag}_c.c" | wc -l | tr -d ' ') 行"
        diff -u "tmp/lower_diff/${tag}_py.c" "tmp/lower_diff/${tag}_c.c" \
            > "tmp/lower_diff/${tag}.diff" || true
        FAIL=$((FAIL+1))
    fi
done

echo ""
echo "lower_diff: $PASS PASS / $FAIL FAIL / $SKIP SKIP"
[ $FAIL -eq 0 ]
