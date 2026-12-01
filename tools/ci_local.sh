#!/bin/sh
# 本地门禁（ADR-29/30）：提交前最低标准；--san 与随机种子为增强项
set -e
cd "$(dirname "$0")/.."
# 套件进程彼此隔离（per-PID temp），默认 4 路并行；TRV_GATE_JOBS=1 回退串行
JOBS=${TRV_GATE_JOBS:-4}
if [ "${TRV_GATE_FULL:-0}" = "1" ]; then
    exec python3 tests/run_all_tests.py --jobs "$JOBS" "$@"
fi
exec python3 tests/run_all_tests.py --fast --jobs "$JOBS" "$@"
