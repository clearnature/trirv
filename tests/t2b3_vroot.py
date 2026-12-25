#!/usr/bin/env python3
"""W3.2-1 T2-b-3 虚根锁（DEF-VROOT-01；方案 A：cfront 式前缀虚根）——单轨 HIR。

契约（docs/arch/t2b3-vroot-layout.md）：
  A 非多态位 0 基 + B 首次引入虚函数 =
    struct B { struct B_v *__vtbl;  /* 0 */
               void *__owner;       /* 9 */
               struct A __base;     /* 18 */
               B 自身成员... };
  - A 单独对象不变；B 的派生类 C 不再加头（B 已是虚根）。
  - B 对象尺寸按 9 tryte 对齐：A=9 → B=18+9+9=36（本锁用降级 C 逐字段偏移/尺寸核）。
  - STRUCT 行布局断言（HIR）：B 字段偏移 0/9/18/27，C 只含 __base/c；无 C 文本路径。
  - test28_access.cpp / test31_casts.cpp 既有单继承经 HIR 保持原 VM exit。

每例两面同值：VM / 宿主 clang++（旧 C 文本第三面与 X1 双轨随 ADR 退役）。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CPP_DIR = os.path.join(ROOT, "cpp", "tests")

VROOT_HEAD = (
    "class A { public: int a; };\n"
    "class B : public A { public: int b; virtual int f() { return a + b; } };\n"
)
VROOT_C = (
    VROOT_HEAD +
    "class C : public B { public: int c; C() : c(4) {} int f() { return 7; } "
    "int g() { return a + b + c; } };\n"
)

# (名字, 源码, 手算期望, 是否做布局断言)
CASES = [
    ("vroot_vcall", VROOT_HEAD +
     "int main() { B x; x.a = 1; x.b = 2; return x.f(); }\n", 3, False),
    ("vroot_upcast", VROOT_HEAD +
     "int main() { B x; x.a = 1; x.b = 2; A* pa = &x; return pa->a; }\n", 1, False),
    ("vroot_typeid", VROOT_HEAD +
     "int main() { B x; B* pb = &x; return (typeid(*pb) == typeid(B)) ? 1 : 0; }\n", 1, False),
    ("vroot_derived_override", VROOT_HEAD +
     "class C : public B { public: int f() { return 7; } };\n"
     "int main() { C c; c.a = 1; c.b = 2; B* pb = &c; return pb->f(); }\n", 7, False),
    ("vroot_derived_member", VROOT_C +
     "int main() { C z; z.a = 1; z.b = 2; return z.g(); }\n", 7, True),
    ("vroot_typeid_derived", VROOT_HEAD +
     "class C : public B { public: int f() { return 7; } };\n"
     "int main() { C c; B* pb = &c; return (typeid(*pb) == typeid(C)) ? 1 : 0; }\n", 1, False),
]

# test28/31：既有单继承兼容锁（单轨 HIR VM exit；原 C 文本 SHA 与 X1 双轨随 ADR 退役）。
LEGACY = [
    ("test28_access", 36),
    ("test31_casts", 177),
]


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def rel(p):
    return os.path.relpath(p, ROOT)


def rm(*ps):
    for p in ps:
        if os.path.exists(p):
            os.remove(p)


def vm_exit(trv):
    v = run([VM, rel(trv)], timeout=60)
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def which(*names):
    for n in names:
        p = shutil.which(n)
        if p:
            return p
    return None


def host_exit(exe):
    try:
        return subprocess.run([exe], cwd=ROOT, capture_output=True, timeout=30).returncode & 0xFF
    except subprocess.TimeoutExpired:
        return None


def build_libs(cc, d):
    args = []
    for name, src, extra in (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
                             ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])):
        out = os.path.join(d, "t2b3_" + name + ".trvo")
        rm(out)
        r = run([cc, src, rel(out)] + extra)
        if r.returncode != 0 or not os.path.exists(out):
            raise RuntimeError("运行库 %s 编不出来：%s" % (name, (r.stderr or "")[-200:]))
        args += ["-l", rel(out)]
    return args


def parse_structs(text):
    rows = {}
    for line in text.splitlines():
        if not line.startswith("STRUCT "):
            continue
        p = line.split()
        if len(p) < 4:
            continue
        fs = []
        for tok in p[4:]:
            parts = tok.rsplit(":", 2)
            if len(parts) == 3:
                try:
                    fs.append((parts[0], parts[1], int(parts[2])))
                except ValueError:
                    pass
        rows[p[1]] = fs
    return rows


def type_size(ty, sizes):
    if ty in ("int",):
        return 9
    if ty in ("char", "bool", "schar", "uchar"):
        return 1
    if ty == "ptr" or ty.startswith("ptr("):
        return 9
    m = re.match(r"^(?:struct|union)\((.+)\)$", ty)
    if m:
        return sizes.get(m.group(1))
    return None


def struct_size(fields, sizes):
    end = 0
    for _n, ty, off in fields:
        sz = type_size(ty, sizes)
        if sz is None:
            return None
        end = max(end, off + sz)
    return (end + 8) // 9 * 9 if end else 0


def layout_problems(hir_text):
    bad = []
    rows = parse_structs(hir_text)
    for tag in ("A", "B", "C"):
        if tag not in rows:
            bad.append("缺少 STRUCT %s 行" % tag)
    if bad:
        return bad
    sizes = {}
    a = rows["A"]
    if [x[0] for x in a] != ["a"] or a[0][2] != 0:
        bad.append("A 应只有 a@0，实际 %r" % (a,))
    sizes["A"] = struct_size(a, {}) or 9
    if sizes["A"] != 9:
        bad.append("A 尺寸应为 9，实际 %r" % (sizes["A"],))
    b = rows["B"]
    names = [x[0] for x in b]
    offs = {x[0]: x[2] for x in b}
    if names[:3] != ["__vtbl", "__owner", "__base"]:
        bad.append("B 头三字段应为 __vtbl/__owner/__base，实际 %r" % (names,))
    if offs.get("__vtbl") != 0 or offs.get("__owner") != 9 or offs.get("__base") != 18:
        bad.append("B 偏移应为 __vtbl=0 __owner=9 __base=18，实际 %r" % (offs,))
    if offs.get("b") != 27:
        bad.append("B.b 偏移应为 27，实际 %r" % (offs.get("b"),))
    sb = struct_size(b, sizes)
    sizes["B"] = sb if sb is not None else 36
    if sb != 36:
        bad.append("B 尺寸应为 36 且 9 对齐，实际 %r" % (sb,))
    c = rows["C"]
    cnames = [x[0] for x in c]
    coffs = {x[0]: x[2] for x in c}
    if not cnames or cnames[0] != "__base" or "__vtbl" in cnames or "__owner" in cnames:
        bad.append("C 只应含 __base 等自身字段（不再加头），实际 %r" % (cnames,))
    else:
        if coffs.get("__base") != 0 or coffs.get("c") != 36:
            bad.append("C 偏移应为 __base=0 c=36，实际 %r" % (coffs,))
    sc = struct_size(c, sizes)
    if sc != 45:
        bad.append("C 尺寸应为 45，实际 %r" % (sc,))
    return bad


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[-320:]) if not cond else ""))

    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    try:
        libs = build_libs(cc, d)
    except RuntimeError as ex:
        check("运行库 .trvo 构建（工作树编译器）", False, str(ex))
        libs = []
    cxx = which("clang++", "g++", "c++")

    # 一、test28/test31 既有单继承兼容锁（单轨 HIR）
    for name, want in LEGACY:
        src = os.path.join(CPP_DIR, name + ".cpp")
        sp = os.path.join(d, name + ".cpp")
        shutil.copyfile(src, sp)
        h1 = os.path.join(d, name + ".hir")
        t1 = os.path.join(d, name + ".trv")
        rm(h1, t1)
        r1 = run([tricpp, rel(sp), rel(h1)], env=env)
        ok_h = r1.returncode == 0 and os.path.exists(h1) and "CPPIR fns=" in (r1.stderr or "")
        check("%s HIR 直出 rc=0 且有 .hir" % name, ok_h, (r1.stderr or "")[-160:])
        r1c = run([cc, "--hir", rel(h1), rel(t1)] + libs) if os.path.exists(h1) else None
        check("%s --hir 编译 rc=0 且有 .trv" % name,
              r1c is not None and r1c.returncode == 0 and os.path.exists(t1),
              (r1c.stderr or "")[-160:] if r1c else "")
        e1 = vm_exit(t1) if os.path.exists(t1) else None
        check("%s HIR VM exit == %d" % (name, want), e1 == want, "exit=%r" % (e1,))

    # 二、虚根：HIR 布局 + VM/宿主 C++ 两面同值
    for name, src, want, do_layout in CASES:
        cwd = os.path.join(d, name)
        os.makedirs(cwd, exist_ok=True)
        sp = os.path.join(cwd, name + ".cpp")
        hp = os.path.join(cwd, name + ".hir")
        tp = os.path.join(cwd, name + ".trv")
        open(sp, "w", encoding="utf-8").write(src)
        rm(hp, tp)
        r = run([tricpp, rel(sp), rel(hp)], env=env)
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s HIR 直出可编（CPPIR 正数）" % name,
              r.returncode == 0 and os.path.exists(hp) and cp is not None
              and int(cp.group(1)) > 0 and int(cp.group(2)) > 0,
              (r.returncode, (r.stderr or "")[-160:]))
        if not os.path.exists(hp):
            continue
        r2 = run([cc, "--hir", rel(hp), rel(tp)] + libs)
        check("%s --hir 消费 rc=0" % name,
              r2.returncode == 0 and os.path.exists(tp), (r2.stderr or "")[-160:])
        e = vm_exit(tp) if os.path.exists(tp) else None
        check("%s VM exit == %d" % (name, want), e == want, "got=%r" % (e,))
        if cxx:
            hpp = os.path.join(cwd, name + ".hostpp")
            rcxx = run([cxx, "-std=c++17", "-w", "-include", "typeinfo", "-o", rel(hpp), rel(sp)])
            eh = host_exit(hpp) if rcxx.returncode == 0 else None
            check("%s 宿主 clang++ exit == %d" % (name, want), eh == want,
                  "rc=%r exit=%r %s" % (rcxx.returncode, eh, (rcxx.stderr or "")[-160:]))
        if do_layout:
            htext = open(hp, encoding="utf-8", errors="replace").read()
            probs = layout_problems(htext)
            check("%s STRUCT 布局断言（B 0/9/18/27、C 0/36、尺寸 36/45）" % name,
                  not probs, "; ".join(probs))

    n_case = len(CASES)
    print("W3.2-1 虚根锁（DEF-VROOT-01 / 方案 A：前缀头 0/9/18；单轨 HIR）：%d 例 + test28/31 兼容，共 %d PASS / %d FAIL" % (
        n_case, sum(rows), len(rows) - sum(rows)))
    return 0 if all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
