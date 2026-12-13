#!/usr/bin/env python3
"""DEF-COMPOUND-AGG-01：聚合体左值的复合赋值是 C 约束违规，必须拒绝。

C23 6.5.16.2：复合赋值的左操作数必须是可修改的算术类型左值（指针仅限 += / -=）。
`struct S s; s *= 1;` 此前被解析成 s = s * 1，两侧都非浮点，语义层复合分支
只在任一侧浮点时检查，于是直接放行；代码生成按结构体整块拷贝，值不变——
编译通过、运行无报错、结果静默不变。

段：
  N  负例：struct / union / 解引用聚合体 × 算术与位运算复合赋值都要拒绝、不产物
  P  正例：合法标量、成员、指针 += / -=、结构体普通赋值与浮点复合赋值回归
  M  --red 变异自证：撤掉聚合体判据，负例重新被接受

用法：python3 tests/trirv_cc_compound_agg.py [--red]
环境变量 TRV_CAGG_CC / TRV_CAGG_CC_SRC 可指定被测二进制 / 源码。
"""
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps

ROOT = _bootstrap._R
CC_SRC = os.environ.get("TRV_CAGG_CC_SRC") or os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
MARK = "aggregate"
ANCHOR = '&&(type_kind(clt)==TY_STRUCT||type_kind(clt)==TY_UNION)'

NEG = [
    ("struct *= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s *= 1; return s.a; }"),
    ("struct += 1", "struct S{int a;};\nint main(void){ struct S s={1}; s += 1; return s.a; }"),
    ("struct -= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s -= 1; return s.a; }"),
    ("struct /= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s /= 1; return s.a; }"),
    ("struct %= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s %= 1; return s.a; }"),
    ("struct <<= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s <<= 1; return s.a; }"),
    ("struct &= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s &= 1; return s.a; }"),
    ("struct ^= 1", "struct S{int a;};\nint main(void){ struct S s={1}; s ^= 1; return s.a; }"),
    ("union *= 1", "union U{int a;};\nint main(void){ union U u; u.a=1; u *= 1; return u.a; }"),
    ("deref struct += 1", "struct S{int a;};\nint main(void){ struct S s={1}; struct S *p=&s; *p += 1; return p->a; }"),
]

POS = [
    ("int *= 3 得 15", "int main(void){ int x=5; x *= 3; return x; }", 15),
    ("int += / -= / /= 得 7", "int main(void){ int x=5; x += 4; x -= 1; x /= 2; return x; }", 4),
    ("char += 得 70", "int main(void){ char c=65; c += 5; return c; }", 70),
    ("数组成员 += 得 42", "int main(void){ int a[2]={40,0}; a[0] += 2; return a[0]; }", 42),
    ("结构体成员 += 得 5", "struct S{int a;};\nint main(void){ struct S s={1}; s.a += 4; return s.a; }", 5),
    ("结构体普通赋值 s=t 得 9", "struct S{int a;};\nint main(void){ struct S s={1}, t={9}; s = t; return s.a; }", 9),
    ("指针 += 2 指向 a[2] 得 33", "int main(void){ int a[4]={11,22,33,44}; int *p=a; p += 2; return *p; }", 33),
    ("浮点 *= 2.0 得 30", "int main(void){ float f=1.5; f *= 2.0; return (int)(f*10.0); }", 30),
    ("_Complex += 得 132（载体是 struct，但语义是算术类型）",
     "_Complex double gz={10,20};\nint main(void){ _Complex double z={1,2}; gz += z;"
     " return (int)__real__(gz)*10 + (int)__imag__(gz); }", 132),
]


def compile(cc, scratch, tag, src, run):
    cf = os.path.join(scratch, tag + ".c")
    tf = os.path.join(scratch, tag + ".trv")
    if os.path.exists(tf):
        os.remove(tf)
    with open(cf, "w") as f:
        f.write(src + "\n")
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                       text=True, timeout=180)
    msg = (r.stderr or "") + (r.stdout or "")
    if not run:
        return r.returncode, msg, tf
    if r.returncode != 0 or not os.path.exists(tf):
        return None, msg, tf
    v = subprocess.run([VM, "-m", "50000000", os.path.relpath(tf, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    for line in v.stderr.splitlines():
        if "exit=" in line:
            return int(line.split("exit=")[-1].split()[0]) & 0xFF, "", tf
    return None, (v.stderr or "")[-160:], tf


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def build_mutant(text, scratch):
    if text.count(ANCHOR) != 1:
        return None, "聚合体复合赋值判据锚命中 %d 次" % text.count(ANCHOR)
    mutated = text.replace(ANCHOR, "&&(0)", 1)
    root = os.path.join(scratch, "mut")
    rel = os.path.relpath(CC_SRC, ROOT).replace(os.sep, "/")
    files = [(p, os.path.relpath(p, ROOT).replace(os.sep, "/")) for p in unity_deps(CC_SRC)]
    if any(r.startswith("..") for _, r in files):
        return None, "unity 闭包不全在仓库内"
    for src, r in files:
        dst = os.path.join(root, r)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
    mut_src = os.path.join(root, rel)
    with open(mut_src, "w") as f:
        f.write(mutated)
    exe = os.path.join(root, "cc_cagg_mut")
    b = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                       + ["-o", exe, mut_src], cwd=ROOT, capture_output=True,
                      text=True, timeout=600)
    if b.returncode != 0 or not os.path.exists(exe):
        return None, "变异编译失败：" + (b.stderr or b.stdout)[-240:]
    return exe, ""


def main():
    cc = os.environ.get("TRV_CAGG_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    rows = []

    def check(name, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name,
                           (": " + " ".join(str(detail).split())[-240:]) if not ok else ""))

    for i, (name, src) in enumerate(NEG):
        rc, msg, tf = compile(cc, scratch, "neg%d" % i, src, False)
        check("N %s 必须拒绝且不产物" % name,
              rc != 0 and MARK in msg and not os.path.exists(tf),
              "rc=%d artifact=%s diag=%s" % (rc, os.path.exists(tf), msg[-180:]))
    for i, (name, src, want) in enumerate(POS):
        got, err, _ = compile(cc, scratch, "pos%d" % i, src, True)
        check("P %s" % name, got == want, err or "exit=%r want=%d" % (got, want))

    if "--red" in sys.argv:
        text = open(CC_SRC, encoding="utf-8", errors="replace").read()
        mutant, why = build_mutant(text, scratch)
        check("M1 变异编译器构建成功", mutant is not None, why)
        if mutant:
            ref = os.environ.get("TRV_CAGG_CC") or build_host_cc()
            check("M1 变异编译器与原样二进制不同", sha(mutant) != sha(ref))
            src = NEG[0][1]
            rr, rmsg, rtf = compile(ref, scratch, "red_ref", src, False)
            mr, _, mtf = compile(mutant, scratch, "red_mut", src, False)
            check("M1 原样拒绝、变异体接受并产物",
                  rr != 0 and not os.path.exists(rtf) and mr == 0 and os.path.exists(mtf),
                  "ref_rc=%d mut_rc=%d mut_artifact=%s" % (rr, mr, os.path.exists(mtf)))

    passed = sum(rows)
    print("compound-assignment-to-aggregate lock: RESULT PASS %d / FAIL %d" %
          (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
