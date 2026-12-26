#!/bin/sh
# 本地门禁（ADR-29/30）：提交前最低标准；--san 与随机种子为增强项
set -e
cd "$(dirname "$0")/.."
# 套件进程彼此隔离（per-PID temp），在 36 线程 Linux 质检机默认 16 路并行；
# macOS 8 核可显式 TRV_GATE_JOBS=4；TRV_GATE_JOBS=1 回退串行。
JOBS=${TRV_GATE_JOBS:-16}
HOSTCC=$(python3 -c 'import sys; sys.path.insert(0, "tests"); import _build_cache; print(_build_cache.HOSTCC)')
echo "HOSTCC=$HOSTCC"
"$HOSTCC" --version 2>/dev/null | head -n 1
echo "TARGET=$(uname -s)/$(uname -m) CC_TARGET=$("$HOSTCC" -dumpmachine 2>/dev/null || echo unknown) JOBS=$JOBS"
if [ "${TRV_GATE_FULL:-0}" = "1" ]; then
    # 全量由 run_all_tests.py 运行；其中 lsan_audit.py 为 slow 套件（--fast 跳过，gate_fast 不跑）。
    exec python3 tests/run_all_tests.py --jobs "$JOBS" "$@"
fi
exec python3 tests/run_all_tests.py --fast --jobs "$JOBS" "$@"
