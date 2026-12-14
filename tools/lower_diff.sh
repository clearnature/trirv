#!/bin/bash
# lower_diff.sh —— lower 字节恒等（冻结 oracle 版，M4-08 / W4 第 1 步）。
# 判据：tricpp 的降级 C SHA256 == Golden 冻结物里的 lowered_sha256；
# 反例按预期拒绝。Python 原型（cpp/src/transpiler.py）不再参与门禁。
# 用法：tools/lower_diff.sh [测试名 …]
set -e
cd "$(dirname "$0")/.."
exec python3 tools/lower_freeze.py "$@"
