#!/bin/bash
# gate_diff.sh —— 全量语料端到端差分验收（L1 硬闸，W3.6 冻结 Golden 版）。
# 判据：C 前端 tricpp → .c → trirv_cc → .trv → VM exit == Golden 冻结 exit；
#       反例按 Golden 拒绝。Python 原型（cpp/src/transpiler.py）已退役，
#       不再参与门禁；实现复用 tests/cpp_cport_e2e.py。
# 用法：tools/gate_diff.sh
set -e
cd "$(dirname "$0")/.."
exec python3 tests/cpp_cport_e2e.py
