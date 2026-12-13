#!/usr/bin/env python3
"""DEF-FCMP-TYPE-01：比较与逻辑运算的结果类型必须是 int，不能沿用操作数类型。

C23 6.5.8 / 6.5.9 / 6.5.13 / 6.5.14：关系、相等、逻辑与、逻辑或的结果类型都是 int，
与浮点操作数无关。trirv_cc 的 expr_type_calc 的 N_BIN 没有比较/逻辑分支，直接走
type_usual_arith：`double a,b` 上的 `a==b` 被标成 double，于是
  `int r=(a==b)` 把 0/1 结果再经 FCVT.W.T 当 TF45 raw 截断 → 0；
  `(a==b)+7` 走混合算术把 7 转 TF45 再加 raw → 巨大错值。
if/while 条件与直接打印不走这条转换，所以此前看起来是对的。

段：
  C  _Generic 关联与值：比较 / 逻辑 / 算术上下文 / 转 double / long long 比较
  R  回归：if 条件、整数比较、char 比较（修复前后都必须正确）
  M  --red 变异自证：撤掉比较/逻辑的 int 分支，C1 与 C6 必须变红

用法：python3 tests/trirv_cc_cmp_type.py [--red]
环境变量 TRV_CMPTYPE_CC / TRV_CMPTYPE_CC_SRC 可指定被测二进制 / 源码。
"""
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps

ROOT = _bootstrap._R
CC_SRC = os.environ.get("TRV_CMPTYPE_CC_SRC") or os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
ANCHOR = 'if(!strcmp(n->s,"<")||!strcmp(n->s,">")||!strcmp(n->s,"<=")||'

CASES = [
    ("C1 _Generic(a==b) 关联 int",
     "int main(void){ double a=1.5, b=1.5;\n"
     "  return _Generic(a==b, int: 1, double: 2, default: 3); }", 1),
    ("C2 _Generic(a<b) 关联 int",
     "int main(void){ double a=1.5, b=2.5;\n"
     "  return _Generic(a<b, int: 1, double: 2, default: 3); }", 1),
    ("C3 _Generic(a&&b) 关联 int",
     "int main(void){ double a=1.5, b=2.5;\n"
     "  return _Generic(a&&b, int: 1, double: 2, default: 3); }", 1),
    ("C4 int r=(a==b) 得 1",
     "int main(void){ double a=1.5, b=1.5; int r=(a==b); return r; }", 1),
    ("C5 int r=(a<b) 得 1",
     "int main(void){ double a=1.5, b=2.5; int r=(a<b); return r; }", 1),
    ("C6 (a==b)+7 得 8",
     "int main(void){ double a=1.5, b=1.5; return (int)((a==b)+7); }", 8),
    ("C7 (a<b)&&(b<c) 得 1",
     "int main(void){ double a=1.5, b=2.5, c=3.5; int r=(a<b)&&(b<c); return r; }", 1),
    ("C8 (a==b)||(a<b) 得 1",
     "int main(void){ double a=1.5, b=2.5; int r=(a==b)||(a<b); return r; }", 1),
    ("C9 double d=(a==b) 经 i2f 得 1.0",
     "int main(void){ double a=1.5, b=1.5; double d=(a==b); return (int)d*10; }", 10),
    ("C10 long long 比较存 int 得 0 / 1",
     "int main(void){ int r=(1LL==2LL); int s=(2LL==2LL); return r*10+s; }", 1),
    ("C11 _Generic(1LL==2LL) 关联 int",
     "int main(void){\n"
     "  return _Generic(1LL==2LL, int: 1, long long: 2, default: 3); }", 1),
    ("R1 if(a==b) 条件回归",
     "int main(void){ double a=1.5, b=1.5; if(a==b) return 7; return 3; }", 7),
    ("R2 整数比较回归",
     "int main(void){ int x=3, y=4; return (x<y)*10 + (x==y); }", 10),
    ("R3 char 比较回归",
     "int main(void){ char c=65; int r=(c=='A'); return r*10 + (c!='B'); }", 11),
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
    i = text.find(ANCHOR)
    if i < 0 or text.count(ANCHOR) != 1:
        return None, "比较/逻辑 int 分支锚命中 %d 次" % text.count(ANCHOR)
    # 整个 if 语句（从锚到紧随的 return 行）替换为空——等价于修复前的 N_BIN。
    j = text.index("return type_basic(CX.types,TY_INT);", i)
    k = text.index("\n", j) + 1
    mutated = text[:i] + text[k:]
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
    exe = os.path.join(root, "cc_cmptype_mut")
    b = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                       + ["-o", exe, mut_src], cwd=ROOT, capture_output=True,
                      text=True, timeout=600)
    if b.returncode != 0 or not os.path.exists(exe):
        return None, "变异编译失败：" + (b.stderr or b.stdout)[-240:]
    return exe, ""


def main():
    cc = os.environ.get("TRV_CMPTYPE_CC") or build_host_cc()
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
            ref = os.environ.get("TRV_CMPTYPE_CC") or build_host_cc()
            check("M1 变异编译器与原样二进制不同", sha(mutant) != sha(ref))
            c1, c6 = CASES[0], CASES[5]
            rg, _ = compile_run(ref, scratch, "red_ref_c1", c1[1], c1[2])
            mg, _ = compile_run(mutant, scratch, "red_mut_c1", c1[1], c1[2])
            check("M1 原样 C1 = 1、变异体 C1 = 2", rg == 1 and mg == 2,
                  "ref=%r mut=%r" % (rg, mg))
            r6, _ = compile_run(ref, scratch, "red_ref_c6", c6[1], c6[2])
            m6, _ = compile_run(mutant, scratch, "red_mut_c6", c6[1], c6[2])
            check("M1 原样 C6 = 8、变异体 C6 错值", r6 == 8 and m6 != 8,
                  "ref=%r mut=%r" % (r6, m6))

    passed = sum(rows)
    print("comparison-result-type lock: RESULT PASS %d / FAIL %d" %
          (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
