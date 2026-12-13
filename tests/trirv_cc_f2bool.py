#!/usr/bin/env python3
"""DEF-F2BOOL-CAST-01：浮点值转 _Bool 必须按「非零即真」，不能先向零截断。

C23 6.3.1.2：任何标量转 _Bool，结果等于「值是否与 0 比较不等」——0.5 为真、1e-10 为真、
-0.5 为真、±0.0 为假。-0.0 的 TF45 raw 非零（符号 trit），所以判真必须走
emit_ftruth（FEQ(a,+0.0) 取反）而不是 raw != 0，更不能先 f2i 向零截断。

已修（B4-d）：赋值语句 `b = 0.5`。本锁覆盖其余路径：强转、声明初始化（局部 / 聚合体成员 /
数组元素 / 全局）、实参与返回。

用法：python3 tests/trirv_cc_f2bool.py [--red]
环境变量 TRV_F2BOOL_CC / TRV_F2BOOL_CC_SRC 可指定被测二进制 / 源码。
"""
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps

ROOT = _bootstrap._R
CC_SRC = os.environ.get("TRV_F2BOOL_CC_SRC") or os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
ANCHOR = "if(et&&type_is_float_t(et)&&!expr_has_cx_part(n->e)){"

CASES = [
    ("B1 声明 _Bool b=0.5 得 1",
     "int main(void){ _Bool b=0.5; return b; }", 1),
    ("B2 强转 (_Bool)0.5 得 1",
     "int main(void){ _Bool b=(_Bool)0.5; return b; }", 1),
    ("B3 强转存 int 得 1",
     "int main(void){ int r=(_Bool)0.5; return r; }", 1),
    ("B4 强转 -0.0 得 0",
     "int main(void){ _Bool b=(_Bool)-0.0; return b; }", 0),
    ("B5 声明 0.0 得 0",
     "int main(void){ _Bool b=0.0; return b; }", 0),
    ("B6 声明 1e-10 得 1（向零截断会得 0）",
     "int main(void){ _Bool b=1e-10; return b; }", 1),
    ("B7 声明 -0.5 得 1",
     "int main(void){ _Bool b=-0.5; return b; }", 1),
    ("B8 实参 f(0.5) 得 1",
     "int f(_Bool b){ return b; } int main(void){ return f(0.5); }", 1),
    ("B9 实参 f(-0.0) 得 0",
     "int f(_Bool b){ return b; } int main(void){ return f(-0.0); }", 0),
    ("B10 返回 _Bool g(){return 0.5} 得 1",
     "_Bool g(void){ return 0.5; } int main(void){ return g(); }", 1),
    ("B11 返回 -0.0 得 0",
     "_Bool g(void){ return -0.0; } int main(void){ return g(); }", 0),
    ("B12 数组元素 {0.5,0.0} 得 10",
     "int main(void){ _Bool a[2]={0.5,0.0}; return a[0]*10+a[1]; }", 10),
    ("B13 全局静态 _Bool g=0.5 得 1",
     "_Bool g=0.5; int main(void){ return g; }", 1),
    ("B14 赋值回归 b=0.5 得 1（B4-d 已修）",
     "int main(void){ _Bool b=0; b=0.5; return b; }", 1),
    ("B15 复合赋值回归 b+=0.5 得 1（B4-d 已修）",
     "int main(void){ _Bool b=0; b+=0.5; return b; }", 1),
    ("B16 聚合体成员 {0.5} 得 1",
     "struct S{ _Bool b; }; int main(void){ struct S s={0.5}; return s.b; }", 1),
    ("B17 常量折叠 (1.0-1.0) 得 0",
     "int main(void){ _Bool b=(_Bool)(1.0-1.0); return b; }", 0),
]


def compile_run(cc, scratch, name, src, want):
    cf = os.path.join(scratch, name.split()[0] + ".c")
    tf = os.path.join(scratch, name.split()[0] + ".trv")
    if os.path.exists(tf):
        os.remove(tf)
    with open(cf, "w") as f:
        f.write(src + "\n")
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                       text=True, timeout=180)
    if r.returncode != 0 or not os.path.exists(tf):
        return None, ((r.stderr or "") + (r.stdout or ""))[-240:]
    v = subprocess.run([VM, "-m", "50000000", os.path.relpath(tf, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    for line in v.stderr.splitlines():
        if "exit=" in line:
            return int(line.split("exit=")[-1].split()[0]) & 0xFF, ""
    return None, (v.stderr or "")[-160:]


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def build_mutant(text, scratch):
    if text.count(ANCHOR) != 1:
        return None, "BOOL 强转真值分支锚命中 %d 次" % text.count(ANCHOR)
    # 变异：强转分支退回「先 f2i 再归一」——只有它被打中，声明路径保持修复后行为。
    old = ANCHOR + "\n                int v=eval(n->e);\n                return emit_ftruth(v,d0);"
    new = ANCHOR + "\n                int v=eval(n->e);\n                return emit_fcvt_raw(v,0,d0);"
    if text.count(old) != 1:
        return None, "强转真值语句锚命中 %d 次" % text.count(old)
    mutated = text.replace(old, new, 1)
    if mutated == text:
        return None, "变异未改变源码"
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
    exe = os.path.join(root, "cc_f2bool_mut")
    b = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                       + ["-o", exe, mut_src], cwd=ROOT, capture_output=True,
                      text=True, timeout=600)
    if b.returncode != 0 or not os.path.exists(exe):
        return None, "变异编译失败：" + (b.stderr or b.stdout)[-240:]
    return exe, ""


def main():
    cc = os.environ.get("TRV_F2BOOL_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    rows = []

    def check(name, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name,
                           (": " + " ".join(str(detail).split())[-240:]) if not ok else ""))

    for name, src, want in CASES:
        got, err = compile_run(cc, scratch, name, src, want)
        check(name, got == want, err or "exit=%r want=%d" % (got, want))

    if "--red" in sys.argv:
        text = open(CC_SRC, encoding="utf-8", errors="replace").read()
        mutant, why = build_mutant(text, scratch)
        check("M1 变异编译器构建成功", mutant is not None, why)
        if mutant:
            ref = os.environ.get("TRV_F2BOOL_CC") or build_host_cc()
            check("M1 变异编译器与原样二进制不同", sha(mutant) != sha(ref))
            b1, b2 = CASES[0], CASES[1]
            rg, _ = compile_run(ref, scratch, "red_ref_b2", b2[1], b2[2])
            mg, _ = compile_run(mutant, scratch, "red_mut_b2", b2[1], b2[2])
            check("M1 原样 B2 = 1、变异体 B2 = 0", rg == 1 and mg == 0,
                  "ref=%r mut=%r" % (rg, mg))
            r1, _ = compile_run(ref, scratch, "red_ref_b1", b1[1], b1[2])
            m1, _ = compile_run(mutant, scratch, "red_mut_b1", b1[1], b1[2])
            check("M1 对照：声明路径 B1 在变异体上仍为 1", r1 == 1 and m1 == 1,
                  "ref=%r mut=%r" % (r1, m1))

    passed = sum(rows)
    print("float-to-bool lock: RESULT PASS %d / FAIL %d" %
          (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
