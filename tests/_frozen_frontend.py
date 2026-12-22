#!/usr/bin/env python3
"""W3.6 冻结对照读取器：不再 import/调用 Python 前端。

数据来源：
  - `tests/golden/routeb-449962d.json`：77 正例 lowered_sha256/exit + 53 反例 error/code
  - `tests/golden/frontend-frozen.json`：lexer/parse/sema/capacity/scale 的一次冻结快照
所有门禁只读这些冻结件，与已退役 Python 前端无运行期依赖。
"""
import hashlib
import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GOLDEN = os.path.join(ROOT, "tests", "golden", "routeb-449962d.json")
FROZEN = os.path.join(ROOT, "tests", "golden", "frontend-frozen.json")


def golden_entries():
    with open(GOLDEN, encoding="utf-8") as fp:
        return json.load(fp)["entries"]


def snapshot():
    with open(FROZEN, encoding="utf-8") as fp:
        return json.load(fp)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    with open(path, "rb") as fp:
        return sha256_bytes(fp.read())


def golden_diag(entry):
    """Golden negative → (error, code|None)；positive → None。"""
    if entry.get("kind") == "positive":
        return None
    return (entry.get("error"), entry.get("code"))
