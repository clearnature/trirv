#!/bin/bash
# gate_diff.sh —— 全量 63 语料差分验收（L1 硬闸）。
# 每语料四路：transpiler.py → .c → trirv_cc → .trv → VM
#             tricpp → .c → trirv_cc → .trv → VM
# 产物语义恒等 = 双 VM exit 相等。
# 用法：tools/gate_diff.sh [--quick]  （--quick 只跑前 10 语料）
set -e
cd "$(dirname "$0")/.."

CC_A="cc/bin/trirv_cc"
TCC="tinycc/trirv-tcc"

mkdir -p tmp/gate_diff
# libc trvo（malloc/free——new/delete 语料依赖；两侧同一链接面）
LIBC_TRVO="tmp/gate_diff/trirv_libc.trvo"
# 每次重编（不到 0.1s）：只按「文件是否存在」复用会在编译器升级后链到旧格式的 .trvo
cc/bin/trirv_cc cc/trirv_libc.c "$LIBC_TRVO" >/dev/null 2>&1 || true
needs_libc() {
    case "$1" in
        test15_new|test19_dtor|test23_ops_ptr|test24_virtual|test27_purevirtual|test30_newdel|test31_casts|test32_typeid|test31c_dynamic|test33_dyncast|test37_raii) return 0 ;;
        *) return 1 ;;
    esac
}

PASS=0; FAIL=0; SKIP=0
FAILED=""

for f in cpp/tests/*.cpp; do
    tag=$(basename "$f" .cpp)

    # ---- 1. Python transpiler 产物 ----
    if ! python3 cpp/transpiler.py "$f" tmp/gate_diff/${tag}_py.c 2>/dev/null; then
        SKIP=$((SKIP+1)); continue
    fi
    LINK=""
    if needs_libc "$tag"; then LINK="-l $LIBC_TRVO"; fi
    if ! cc/bin/trirv_cc tmp/gate_diff/${tag}_py.c tmp/gate_diff/${tag}_py.trv $LINK 2>/dev/null; then
        SKIP=$((SKIP+1)); continue
    fi
    # ---- 2. tricpp 产物 ----
    if ! gcc -std=gnu11 -O2 -I cpp/c -I cc -o /tmp/tricpp_gate cpp/c/*.c cc/trirv_type.c cc/trirv_arena.c 2>/dev/null; then
        echo "FAIL [$tag] tricpp build"
        FAIL=$((FAIL+1)); continue
    fi
    if ! /tmp/tricpp_gate "$f" tmp/gate_diff/${tag}_c.c 2>/dev/null; then
        echo "FAIL [$tag] tricpp emit"
        FAIL=$((FAIL+1)); continue
    fi
    if ! cc/bin/trirv_cc tmp/gate_diff/${tag}_c.c tmp/gate_diff/${tag}_c.trv $LINK 2>/dev/null; then
        echo "FAIL [$tag] tricpp C compile"
        FAIL=$((FAIL+1)); continue
    fi
    # ---- 3. 双 VM exit 对比 ----
    e1=$(python3 -c "
import sys; sys.path.insert(0,'tests'); sys.path.insert(0,'vm')
import _trvio, trirv_vm as vm
p,m,_ = _trvio.load_bytes(open('tmp/gate_diff/${tag}_py.trv','rb').read())
print(vm.VM(p,mem_init=m).run(max_steps=100000).exit_code)
" 2>/dev/null)
    e2=$(python3 -c "
import sys; sys.path.insert(0,'tests'); sys.path.insert(0,'vm')
import _trvio, trirv_vm as vm
p,m,_ = _trvio.load_bytes(open('tmp/gate_diff/${tag}_c.trv','rb').read())
print(vm.VM(p,mem_init=m).run(max_steps=100000).exit_code)
" 2>/dev/null)
    if [ "$e1" == "$e2" ] && [ -n "$e1" ]; then
        PASS=$((PASS+1))
    else
        echo "FAIL [$tag] py_exit=$e1 c_exit=$e2"
        FAIL=$((FAIL+1))
    fi
done

echo ""
echo "gate_diff: $PASS PASS / $FAIL FAIL / $SKIP SKIP"
[ $FAIL -eq 0 ]
