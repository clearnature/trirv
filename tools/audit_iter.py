#!/usr/bin/env python3
"""audit_iter —— 已退役（W3.6 / M4 W4a）。

它审计的是待退役的 Python 前端（cpp/src）；W3.6 起门禁只消费冻结 Golden /
C 前端，本工具不再有活调用者。历史用例与结果见 cpp/ARCHITECTURE.md 与
docs/arch/m3-m4-completion-audit.md。
"""
import sys

sys.stderr.write("audit_iter 已退役（W3.6）：历史 Python 前端审计工具，不再参与门禁。\n")
sys.exit(1)
