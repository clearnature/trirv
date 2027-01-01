#!/usr/bin/env python3
"""gen_cvm_targets —— 从 isa/targets 生成 CVM 的 C 目标表头。

目标事实单一真源是 `isa/targets/<id>/`；CVM 不手写第二份 Profile 常量。

用法：
  python3 isa/gen_cvm_targets.py            # 重写 vm/c/cvm_targets.h
  python3 isa/gen_cvm_targets.py --check    # 漂移检查（不一致 exit 1）
"""
from __future__ import annotations

import os
import sys


HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)

from isa.targets import list_profiles  # noqa: E402
from isa.misa import misa_value  # noqa: E402
from isa.isa import CSR as _CSR  # noqa: E402
from isa.platform import (  # noqa: E402
    ACLINT_MTIME_BASE,
    ACLINT_MTIMECMP_BASE,
    ACLINT_REGISTER_WORD_TRYTES,
)


OUT = os.path.join(ROOT, "vm", "c", "cvm_targets.h")
DEFAULT_TARGET = "tri_rv40g"


def _c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def render() -> str:
    profiles = list_profiles()
    default = next(p for p in profiles if p.id == DEFAULT_TARGET)
    lines = [
        "/* 由 isa/gen_cvm_targets.py 从 isa/targets 自动生成，勿手改。 */",
        "#ifndef TRV_CVM_TARGETS_H",
        "#define TRV_CVM_TARGETS_H",
        "",
        "typedef struct {",
        "    const char *id;",
        "    const char *name;",
        "    int xlen_trit;",
        "    int word_trytes;",
        "    int nreg;              /* -1 表示规范尚未冻结 */",
        "    int vm_available;      /* 1 = 当前有可执行 CVM 后端 */",
        "    const char *status;",
        "} CvmTargetSpec;",
        "",
        "static const CvmTargetSpec CVM_TARGETS[] = {",
    ]
    for p in profiles:
        nreg = -1 if p.nreg is None else p.nreg
        lines.append(
            "    {%s, %s, %d, %d, %d, %d, %s},"
            % (
                _c_string(p.id),
                _c_string(p.name),
                p.xlen_trit,
                p.word_trytes,
                nreg,
                1 if p.vm_available else 0,
                _c_string(p.implementation_status),
            )
        )
    lines += [
        "};",
        "",
        "#define CVM_TARGET_COUNT (sizeof(CVM_TARGETS) / sizeof(CVM_TARGETS[0]))",
        "#define CVM_DEFAULT_TARGET %s" % _c_string(DEFAULT_TARGET),
        "#define CVM_DEFAULT_XLEN %d" % default.xlen_trit,
        "#define CVM_DEFAULT_WORD_TRYTES %d" % default.word_trytes,
        "#define CVM_DEFAULT_NREG %d" % (default.nreg if default.nreg is not None else -1),
        "#define CVM_MISA_VALUE 0x%016XULL" % misa_value(default),
        "#define CVM_ACLINT_MTIME_BASE 0x%08X" % ACLINT_MTIME_BASE,
        "#define CVM_ACLINT_MTIMECMP_BASE 0x%08X" % ACLINT_MTIMECMP_BASE,
        "#define CVM_ACLINT_REGISTER_WORD_TRYTES %d" % ACLINT_REGISTER_WORD_TRYTES,
        "",
        "/* CSR 地址（由 isa/isa.py 的 CSR 表生成） */",
        *[
            "#define CVM_CSR_%s %d" % (name.upper(), addr)
            for name, addr in sorted(_CSR.items())
        ],
        "",
        "#endif /* TRV_CVM_TARGETS_H */",
        "",
    ]
    return "\n".join(lines)


def main(argv) -> int:
    check = "--check" in argv[1:]
    text = render()
    if check:
        try:
            old = open(OUT, encoding="utf-8").read()
        except OSError as exc:
            print(f"CVM_TARGETS 检查失败：读不到 {OUT}: {exc}", file=sys.stderr)
            return 1
        if old != text:
            print(f"CVM_TARGETS 漂移：{OUT} 与 isa/targets 不一致；请运行 python3 isa/gen_cvm_targets.py",
                  file=sys.stderr)
            return 1
        print("CVM_TARGETS OK：cvm_targets.h 与 isa/targets 一致（7 个 Profile）")
        return 0
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as f:
        f.write(text)
    print(f"写入 {OUT}（{len(list_profiles())} 个 Profile）")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
