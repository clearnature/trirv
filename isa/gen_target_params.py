#!/usr/bin/env python3
"""gen_target_params —— 从 isa/targets 生成目标参数表与测试参数。

单一真源是 isa/targets/<id>/__init__.py（ProfileSpec + TargetABI/BackendTarget）。
本生成器只做确定性渲染：
  - tests/targets/target_params.json：测试/文档使用的目标参数表；
  - vm/c/target_params.h：C 侧目标参数头（P1-1 生成，供后续 P2 消费）。

用法：
  python3 isa/gen_target_params.py           # 重写生成物
  python3 isa/gen_target_params.py --check   # 漂移检查（不一致 exit 1）
"""
from __future__ import annotations

import json
import os
import sys


HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)

from isa.targets import (  # noqa: E402
    backend_target_of,
    list_profiles,
    target_abi_of,
    validate_registry,
    width_family_of,
)

OUT_JSON = os.path.join(ROOT, "tests", "targets", "target_params.json")
OUT_HEADER = os.path.join(ROOT, "vm", "c", "target_params.h")


def build_document() -> dict:
    profiles = []
    for p in list_profiles():
        width = width_family_of(p).as_dict()
        abi = target_abi_of(p)
        backend = backend_target_of(p)
        profiles.append({
            "id": p.id,
            "name": p.name,
            "implementation_status": p.implementation_status,
            "vm_available": p.vm_available,
            "extension_modules": list(p.extension_modules),
            "privilege_modes": list(p.privilege_modes),
            "pending_fields": list(p.pending_fields),
            "width": width,
            "abi": abi.as_dict() if abi is not None else None,
            "backend": backend.as_dict() if backend is not None else None,
        })
    return {"schema": "trirv-target-params-v1", "profiles": profiles}


def render_json(doc: dict) -> str:
    return json.dumps(doc, ensure_ascii=False, indent=2, sort_keys=True) + "\n"


def _c_str(value):
    if value is None:
        return "NULL"
    return '"' + str(value).replace("\\", "\\\\").replace('"', '\\"') + '"'


def render_header(doc: dict) -> str:
    lines = [
        "/* 由 isa/gen_target_params.py 从 isa/targets 自动生成，勿手改。 */",
        "#ifndef TRV_TARGET_PARAMS_H",
        "#define TRV_TARGET_PARAMS_H",
        "",
        "typedef struct {",
        "    const char *id;",
        "    const char *name;",
        "    int xlen_trit;",
        "    int word_trytes;",
        "    int nreg;",
        "    int nreg_field_trits;",
        "    int instr_width_trits;",
        "    int long_instr_width;",
        "    int imm7_trits;",
        "    int imm13_trits;",
        "    int freg_count;",
        "    int char_trytes;",
        "    int int_trytes;",
        "    int ptr_trytes;",
        "    int long_long_trytes;",
        "    int align_trytes;",
        "    int vla_align_trytes;",
        "    int stack_align_trytes;",
        "    const char *stack_growth;",
        "    const char *syscall_abi;",
        "    const char *binary_c_mode;",
        "    const char *backend;",
        "    int default_target;",
        "} TrvTargetParams;",
        "",
        "static const TrvTargetParams TRV_TARGET_PARAMS[] = {",
    ]
    for p in doc["profiles"]:
        w = p["width"]
        abi = p["abi"] or {}
        backend = p["backend"] or {}
        lines.append(
            "    {%s, %s, %d, %d, %d, %d, %d, %d, %d, %d, %d, "
            "%d, %d, %d, %d, %d, %d, %d, %s, %s, %s, %s, %d},"
            % (
                _c_str(p["id"]), _c_str(p["name"]),
                w["xlen_trit"], w["word_trytes"], w["nreg"],
                -1 if w["nreg_field_trits"] is None else w["nreg_field_trits"],
                -1 if w["instr_width_trits"] is None else w["instr_width_trits"],
                -1 if w["long_instr_width"] is None else w["long_instr_width"],
                -1 if w["imm7_trits"] is None else w["imm7_trits"],
                -1 if w["imm13_trits"] is None else w["imm13_trits"],
                -1 if w["freg_count"] is None else w["freg_count"],
                -1 if abi.get("char_trytes") is None else abi["char_trytes"],
                -1 if abi.get("int_trytes") is None else abi["int_trytes"],
                -1 if abi.get("ptr_trytes") is None else abi["ptr_trytes"],
                -1 if abi.get("long_long_trytes") is None else abi["long_long_trytes"],
                -1 if abi.get("align_trytes") is None else abi["align_trytes"],
                -1 if abi.get("vla_align_trytes") is None else abi["vla_align_trytes"],
                -1 if abi.get("stack_align_trytes") is None else abi["stack_align_trytes"],
                _c_str(abi.get("stack_growth")),
                _c_str(abi.get("syscall_abi")),
                _c_str(abi.get("binary_c_mode")),
                _c_str(backend.get("backend")),
                1 if backend.get("default") else 0,
            )
        )
    lines += [
        "};",
        "",
        "#define TRV_TARGET_PARAMS_COUNT (sizeof(TRV_TARGET_PARAMS) / sizeof(TRV_TARGET_PARAMS[0]))",
        "",
        "#endif /* TRV_TARGET_PARAMS_H */",
        "",
    ]
    return "\n".join(lines)


def main(argv) -> int:
    check = "--check" in argv[1:]
    validate_registry(list_profiles())
    doc = build_document()
    rendered = {
        OUT_JSON: render_json(doc),
        OUT_HEADER: render_header(doc),
    }
    if check:
        for path, want in rendered.items():
            try:
                old = open(path, encoding="utf-8").read()
            except OSError as exc:
                print(f"TARGET_PARAMS 检查失败：读不到 {path}: {exc}", file=sys.stderr)
                return 1
            if old != want:
                print(f"TARGET_PARAMS 漂移：{path} 与 isa/targets 不一致；请运行 python3 isa/gen_target_params.py",
                      file=sys.stderr)
                return 1
        print(f"TARGET_PARAMS OK：target_params.json/.h 与 isa/targets 一致（{len(doc['profiles'])} 个 Profile）")
        return 0
    for path, text in rendered.items():
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        print(f"写入 {path}")
    print(f"TARGET_PARAMS 已生成（{len(doc['profiles'])} 个 Profile）")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
