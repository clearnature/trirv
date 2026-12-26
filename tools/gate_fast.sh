#!/usr/bin/env sh
# 固定快车道（用户 2026-12-07 晚批准的验证矩阵：worktree/主树调试层）。
# 三层：
#   --quick  L0：①②⑤⑥（跳过 diffid/heap；目标 ≤30s）
#   默认     L1：①②③⑤⑥ + ④ heap（仅 master warm；实测约 5min；2-3min 目标受 self ASan 对象 ~4min 下界限制）
#   --full   完整快车道：①②③④⑤⑥（heap 即使 master 冷也跑）
# 六类：类型探针、VMT、差分恒等、堆探针、契约锁、格式门。
# 用法：tools/gate_fast.sh [--quick|--full] [标签]
# 全量与 L3 不在此层：定稿提交前另跑 L3；全量只在里程碑（B6/B7 落地、C2 收官、红线修复、
# 锁结构性变更）触发——见提交矩阵。
# 退出码（2026-12-13 加）：各类里任一红即非 0。此前只有构建失败才非 0，探针红与差分不同
# 都只是打印——diffid.py 有差异时退出码仍是 0，B4-d 实测 5 个目标文件不同而快车道 rc=0。
# 同日再加固 ③：改用入库的 tools/diffid.py，基线从提交源码重建，不再依赖 tmp/ 里的旧脚本与旧二进制；
# 不再按汇总行 grep（那条兜底只看「不同 0」，看不到接受数缩水）。
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
D=$ROOT/tmp/routeb/fastlane
MODE=default
T=fast
for arg in "$@"; do
  case "$arg" in
    --quick) MODE=quick ;;
    --full) MODE=full ;;
    --help|-h)
      cat <<'EOF'
用法: tools/gate_fast.sh [--quick|--full] [标签]
  --quick  L0：①②⑤⑥（跳过 diffid/heap；目标 ≤30s）
  默认     L1：①②③⑤⑥ + ④ heap（仅 master warm；实测约 5min；2-3min 目标受 self ASan 对象 ~4min 下界限制）
  --full   完整快车道：①②③④⑤⑥（heap 即使 master 冷也跑）
  diffid 并行度：TRV_DIFFID_JOBS（默认 8）
  --help   本说明
EOF
      exit 0 ;;
    -*) echo "未知参数：$arg（用 --help）" >&2; exit 2 ;;
    *) T=$arg ;;
  esac
done
mkdir -p "$D"
cd "$ROOT" || exit 9
# 宿主标准与门禁统一：TRV_HOSTCC > CC > clang（缺失时退回 gcc）。
HOSTCC=${TRV_HOSTCC:-${CC:-clang}}
command -v "$HOSTCC" >/dev/null 2>&1 || HOSTCC=gcc
if command -v sha256sum >/dev/null 2>&1; then
  SHA256="sha256sum"
else
  SHA256="shasum -a 256"
fi
echo "== 源码 sha256 $($SHA256 cc/cc.c | cut -c1-16)，$(wc -l < cc/cc.c | tr -d ' ') 行"
t0=$(date +%s)
bad=0
if [ "$MODE" != "quick" ]; then
  "$HOSTCC" -std=gnu11 -O2 -I cpp/c/port_host -I cc -o "$D/cc_$T" cc/cc.c || { echo "构建失败"; exit 6; }
  clang -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wno-deprecated-declarations \
        -I cpp/c/port_host -I cc -o $D/cc_${T}_asan cc/cc.c 2> $D/build_${T}_asan.txt || { tail -n 12 $D/build_${T}_asan.txt; exit 5; }
fi
master_warm() {
  python3 - <<'PY'
import os, sys
sys.path.insert(0, "tests")
try:
    import _selfhost_master as m
    key = m.key_of(m.ROOT, m.variant_from_env())
    sys.exit(0 if os.path.exists(os.path.join(m.MASTER_ROOT, key, "result.json")) else 1)
except Exception:
    sys.exit(1)
PY
}
echo "== ① 类型探针"
for s in cc_type_unit type_coverage; do
  python3 tests/$s.py > $D/${T}_$s.txt 2>&1; rc=$?
  printf '%-24s rc=%d  ' $s $rc; tail -n 1 $D/${T}_$s.txt | cut -c1-130
  if [ $rc -ne 0 ]; then grep -E '^FAIL' $D/${T}_$s.txt | head -n 3 | cut -c1-180; bad=1; fi
done
echo "== ② VMT 探针"
python3 tests/cc_vmt_param.py > $D/${T}_vmt.txt 2>&1; rc=$?
printf 'cc_vmt_param        rc=%d  ' $rc; tail -n 1 $D/${T}_vmt.txt | cut -c1-130
if [ $rc -ne 0 ]; then grep -E '^FAIL' $D/${T}_vmt.txt | head -n 3 | cut -c1-180; bad=1; fi
if [ "$MODE" != "quick" ]; then
  echo "== ③ 差分恒等（tools/diffid.py：目标文件层 + 最终链接层 + ASan/UBSan 列；基线从提交源码重建）"
  # ASan 阶段只测行为安全（UAF/越界/UB）；泄漏另立台账由 tests/lsan_audit.py 审计。
  # 仅这一条命令局部关闭 LSan，不能全局设 detect_leaks=0。
  ASAN_OPTIONS=detect_leaks=0 python3 tools/diffid.py $D/cc_$T $D/cc_${T}_asan \
    --jobs "${TRV_DIFFID_JOBS:-8}" > $D/${T}_diffid.txt 2>&1
  rc=$?; echo "diffid rc=$rc"; tail -n 2 $D/${T}_diffid.txt | cut -c1-230
  if [ $rc -ne 0 ]; then grep '^\*\*' $D/${T}_diffid.txt | head -n 6 | cut -c1-200; bad=1; fi
  # 退出码由 tools/diffid.py 自己设：0 成立 / 1 产物不同或 ASan 报错 / 2 没跑成（含任一层接受数低于登记——
  # 「接受 0、不同 0」与链接层空转都不是绿）。此处不再按汇总行兜底。
else
  echo "== ③/④ 跳过（--quick：只跑 ①②⑤⑥）"
fi
run_heap=0
if [ "$MODE" = "full" ]; then
  run_heap=1
elif [ "$MODE" = "default" ] && master_warm; then
  run_heap=1
fi
if [ "$run_heap" = "1" ]; then
  echo "== ④ 堆探针"
  python3 tests/selfhost_heap.py > $D/${T}_heap.txt 2>&1; rc=$?
  grep "峰值" $D/${T}_heap.txt | tail -n 1 | cut -c1-170
  if [ $rc -ne 0 ]; then echo "heap rc=$rc"; bad=1; fi
elif [ "$MODE" = "default" ]; then
  echo "== ④ 堆探针（跳过：master 未 warm；用 --full 强制）"
fi
echo "== ⑤ 契约锁（hir 规格 / hir 校验 / 只读入参；改名与入参类改动的本地拦截）"
for s in cc_hir_spec_lock cc_hir_verify_lock cc_ownership_lock; do
  python3 tests/$s.py > $D/${T}_$s.txt 2>&1; rc=$?
  printf '%-24s rc=%d  ' $s $rc
  grep -E 'PASS /' $D/${T}_$s.txt | tail -n 1 | cut -c1-130
  if [ $rc -ne 0 ]; then grep -E '^FAIL' $D/${T}_$s.txt | head -n 3 | cut -c1-180; bad=1; fi
done
echo "== ⑥ 格式门（docs/CODING-STYLE.md：新增 / 纳管文件必须过 clang-format）"
if command -v clang-format >/dev/null 2>&1; then
  nfmt=0
  if [ -f tools/clang_format_files.txt ]; then
    while IFS= read -r f; do
      case "$f" in ''|\#*) continue ;; esac
      nfmt=$((nfmt+1))
      if [ ! -f "$f" ]; then echo "清单里的文件不存在：$f"; bad=1; continue; fi
      clang-format --style=file --dry-run --Werror "$f" >/dev/null 2>&1 || { echo "格式门红：$f"; bad=1; }
    done < tools/clang_format_files.txt
  fi
  echo "格式门检查 $nfmt 个文件"
else
  echo "clang-format 未安装，格式层 SKIP（CI 机器必须安装）"
fi
t1=$(date +%s)
echo "== 快车道（$MODE）合计 $((t1-t0)) 秒"
if [ $bad -ne 0 ]; then echo "快车道红（见 $D/${T}_*.txt）"; exit 7; fi
exit 0
