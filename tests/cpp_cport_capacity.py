#!/usr/bin/env python3
"""cpp C 移植容量边界套件（单轨 HIR）。

合成语料：64/65 成员、64/65 局部、65 形参、256/257 类、64/65 静态、
64/65 虚槽、300 自由函数。单轨 HIR 后：11 组接受并与 HIR golden 逐字节匹配；
params_65 因 HIR 形参上限 32（生产者 IR_MAXPARAMS 与 cc/cc.c 装载器）按 ADR
归档到 tests/archive/capacity/ 并明确拒绝（形参数超限或无名形参、无产物）。"""
import hashlib
import json
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GOLDEN = os.path.join(ROOT, "tests", "golden", "cpp_capacity_hir_sha.json")
PARAMS65 = os.path.join(ROOT, "tests", "archive", "capacity", "params_65.cpp")


def cases():
    mem = lambda n: ("class Big { public: Big(){} "
                     + "".join(f"int m{i}; " for i in range(n))
                     + "}; int main(){ Big b; return 0; }")
    loc = lambda n: ("int main(){ "
                     + "".join(f"int v{i}=0; " for i in range(n))
                     + f" return v{n-1}; }}")
    par = lambda n: ("int f(" + ",".join(f"int p{i}" for i in range(n))
                     + f"){{ return p{n-1}; }} int main(){{ return f("
                     + ",".join(str(i) for i in range(n)) + "); }")
    cls = lambda n: ("".join(f"class C{i} {{ public: C{i}(){{}} int v; }}; "
                             for i in range(n))
                     + f"int main(){{ C{n-1} c; return 0; }}")
    sta = lambda n: ("class S { public: "
                     + "".join(f"static int s{i}; " for i in range(n))
                     + "}; "
                     + "".join(f"int S::s{i}={i}; " for i in range(n))
                     + f"int main(){{ return S::s{n-1}; }}")
    vir = lambda n: ("class V { public: V(){} "
                     + "".join(f"virtual int f{i}(){{return {i};}} "
                               for i in range(n))
                     + f"}}; int main(){{ V v; return v.f{n-1}(); }}")
    fn = lambda n: ("".join(f"int g{i}(){{return {i};}} " for i in range(n))
                    + f"int main(){{ return g{n-1}(); }}")
    return [
        ("members_64", mem(64)), ("members_65", mem(65)),
        ("locals_64", loc(64)), ("locals_65", loc(65)),
        ("params_65", par(65)),
        ("classes_256", cls(256)), ("classes_257", cls(257)),
        ("statics_64", sta(64)), ("statics_65", sta(65)),
        ("vslots_64", vir(64)), ("vslots_65", vir(65)),
        ("funcs_300", fn(300)),
    ]


def sha256_file(path):
    with open(path, "rb") as fp:
        return hashlib.sha256(fp.read()).hexdigest()


def main():
    binp = build_cport()
    tmp = _bootstrap.run_dir()
    os.makedirs(tmp, exist_ok=True)
    frozen = json.load(open(GOLDEN, encoding="utf-8"))
    env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    ok = fail = 0
    for tag, src in cases():
        cf = os.path.join(tmp, tag + ".cpp")
        hf = os.path.join(tmp, tag + ".hir")
        if os.path.exists(hf):
            os.remove(hf)
        if tag == "params_65":
            src = open(PARAMS65, encoding="utf-8").read()
        open(cf, "w", encoding="utf-8").write(src)
        c = subprocess.run([binp, cf, hf], capture_output=True, text=True,
                           timeout=120, errors="replace", env=env)
        if tag == "params_65":
            if (c.returncode != 0 and not os.path.exists(hf)
                    and "形参数超限或无名形参" in (c.stderr or "")):
                ok += 1
                print(f"  PASS [{tag}] 归档后按 ADR 明确拒收（形参数超限或无名形参）")
            else:
                print(f"  FAIL [{tag}] 应明确拒收 rc={c.returncode} {(c.stderr or '').strip()[:100]}")
                fail += 1
            continue
        want = frozen.get(tag)
        if c.returncode != 0 or not os.path.exists(hf):
            print(f"  FAIL [{tag}] tricpp rc={c.returncode}: {c.stderr.strip()[:100]}")
            fail += 1
        elif want is None:
            print(f"  FAIL [{tag}] HIR golden 缺条目")
            fail += 1
        elif sha256_file(hf) != want:
            print(f"  FAIL [{tag}] HIR 产物与 golden 不同")
            fail += 1
        else:
            ok += 1
    print(f"cpp cport 容量契约（单轨 HIR）：{ok} PASS / {fail} FAIL")
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
