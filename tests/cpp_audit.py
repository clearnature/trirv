#!/usr/bin/env python3
"""cpp 回审模糊契约套件（W3.6 C 前端版）。

口径：运行 tools/audit_probe.py（C 前端 selftest-check 40 用例，10s 超时），
崩溃/挂死/误收任一=FAIL。
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    tool = os.path.join(ROOT, "tools", "audit_probe.py")
    r = subprocess.run([sys.executable, "-I", tool],
                       capture_output=True, text=True, timeout=600)
    out = r.stdout + r.stderr
    m = re.search(r"用例=(\d+)\s+诚实拒绝=(\d+)\s+正常通过=(\d+)\s+"
                  r"崩溃=(\d+)\s+挂死=(\d+)", out)
    if not m:
        print("FAIL audit_probe 无汇总行")
        print(out[-400:])
        sys.exit(1)
    n, honest, ok, crash, hang = (int(x) for x in m.groups())
    bad = crash + hang
    if "误收清单" in out:
        sec = out.split("误收清单", 1)[1]
        if any(ln.strip().startswith("[") for ln in sec.splitlines()):
            bad += 1
    if r.returncode != 0:
        bad += 1
    if bad:
        print(f"FAIL audit_probe: crash={crash} hang={hang} rc={r.returncode}")
        print(out[-600:])
        sys.exit(1)
    print(f"cpp 回审模糊（C 前端）：{n} 用例（诚实拒绝 {honest} / 正常通过 "
          f"{ok}）PASS / 0 FAIL")
    sys.exit(0)


if __name__ == "__main__":
    main()
