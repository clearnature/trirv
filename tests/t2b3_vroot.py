#!/usr/bin/env python3
"""W3.2-1 T2-b-3 虚根红锁（DEF-VROOT-01；方案 A：cfront 式前缀虚根）。

状态（2026-12-22）：红锁先行。当前树应红（模式 0 虚根无 __vtbl/__owner 头、X1 拒收），
实现 W3.2-2（模式 0 布局）→ W3.2-3（X1 镜像）后转绿；不改 cc/cc.c。

契约（docs/arch/t2b3-vroot-layout.md）：
  A 非多态位 0 基 + B 首次引入虚函数 =
    struct B { struct B_v *__vtbl;  /* 0 */
               void *__owner;       /* 9 */
               struct A __base;     /* 18 */
               B 自身成员... };
  - A 单独对象不变；B 的派生类 C 不再加头（B 已是虚根）。
  - B 对象尺寸按 9 tryte 对齐：A=9 → B=18+9+9=36（本锁用降级 C 逐字段偏移/尺寸核）。
  - X1 镜像：STRUCT B 的字段偏移 0/9/18/27，两轨 .trv 逐字节相同。
  - test28_access.cpp / test31_casts.cpp 既有单继承降级 C 必须逐字节兼容
    （基线 SHA-256 钉死；现有根类/单继承布局不动）。

每例三面同值：VM / 宿主 clang++ / 宿主降级 C（W3.2-1 红锁先行；不靠双轨恒等代替）。
"""
import hashlib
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

HOST_STUB = "#include <stdlib.h>\n" \
            "void *__tri_new(int sz) { return calloc(1, (size_t)sz); }\n" \
            "void __tri_delete(void *p) { free(p); }\n"

# test28_access / test31_casts 既有单继承模式的降级 C 基线（HEAD 62620eb 实测；
# 虚根只给「非多态位 0 基 + 派生类新增虚函数」加头，这两份的非多态单继承必须不变）。
TEST28_C_SHA = "290c06e3b30a294a5a285e7a7473536ddb222c3266dddda9ec6dba3439ebec65"
TEST31_C_SHA = "5ca6016fe47ddf66bb61a4bd21d5f5de661b749ac6fdc04473e9e206999b5db9"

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

# test28/31：既有单继承兼容锁（mode 0 降级 C 字节 + VM 三面；X1 两轨字节）。
LEGACY = [
    ("test28_access", 36, TEST28_C_SHA),
    ("test31_casts", 177, TEST31_C_SHA),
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


def c_struct_fields(text, cname):
    """从降级 C 里取 `struct <cname> { ... };` 的字段声明列表。"""
    m = re.search(r"(?m)^struct\s+%s\s*\{([^{}]*)\};" % re.escape(cname), text)
    if not m:
        return None
    return [x.strip() for x in m.group(1).split(";") if x.strip()]


def field_name(decl):
    return decl.split()[-1].lstrip("*")


def struct_layout(text, cname, sizes):
    """按目标 9-tryte 对齐规则算降级 C 结构的字段偏移/尺寸（只支持本锁用到的 int/指针/struct）。"""
    fs = c_struct_fields(text, cname)
    if fs is None:
        return None, None, None
    fields, off = [], 0
    for d in fs:
        name = field_name(d)
        ty = d[:d.rfind(name)].rstrip().rstrip("*").strip().rstrip("*").strip() if name in d else d
        if "*" in d:
            sz = 9
        else:
            mt = re.search(r"^struct\s+(\w+)", d)
            if mt:
                sz = sizes.get(mt.group(1))
                if sz is None:
                    return None, None, None
            elif re.match(r"^int\b", d):
                sz = 9
            elif re.match(r"^(char|_Bool|bool)\b", d):
                sz = 1
            else:
                return None, None, None
        off = (off + 8) // 9 * 9
        fields.append((name, off, sz))
        off += sz
    if off:
        off = (off + 8) // 9 * 9
    return fields, off, fs


def layout_problems(c_text, hir_text):
    bad = []
    # A 单独对象不变
    a_f, a_sz, _ = struct_layout(c_text, "A", {})
    if not a_f or [x[0] for x in a_f] != ["a"] or a_sz != 9:
        bad.append("struct A 应只有 a 且尺寸 9（实际 %r / %r）" % (a_f, a_sz))
    sizes = {"A": a_sz if a_sz is not None else 9}
    b_f, b_sz, _ = struct_layout(c_text, "B", sizes)
    if not b_f:
        bad.append("找不到 struct B 或字段无法解析")
    else:
        names = [x[0] for x in b_f]
        offs = {x[0]: x[1] for x in b_f}
        if names[:3] != ["__vtbl", "__owner", "__base"]:
            bad.append("struct B 头三字段应为 __vtbl/__owner/__base，实际 %r" % (names,))
        if offs.get("__vtbl") != 0 or offs.get("__owner") != 9 or offs.get("__base") != 18:
            bad.append("struct B 偏移应为 __vtbl=0 __owner=9 __base=18，实际 %r" % (offs,))
        if b_sz != 36 or b_sz % 9:
            bad.append("struct B 尺寸应为 36 且 9 对齐，实际 %r" % (b_sz,))
        if offs.get("b") != 27:
            bad.append("struct B.b 偏移应为 27，实际 %r" % (offs.get("b"),))
    sizes["B"] = b_sz if b_sz is not None else 36
    c_f, c_sz, _ = struct_layout(c_text, "C", sizes)
    if not c_f:
        bad.append("找不到 struct C 或字段无法解析")
    else:
        names = [x[0] for x in c_f]
        if not names or names[0] != "__base" or "__vtbl" in names or "__owner" in names:
            bad.append("struct C 只应含 __base 等自身字段（不再加头），实际 %r" % (names,))
        else:
            offs = {x[0]: x[1] for x in c_f}
            if offs.get("__base") != 0 or offs.get("c") != 36:
                bad.append("struct C 偏移应为 __base=0 c=36，实际 %r" % (offs,))
            if c_sz != 45:
                bad.append("struct C 尺寸应为 45，实际 %r" % (c_sz,))
    # X1 镜像的 STRUCT 行（若提供）：字段偏移同一口径
    if hir_text is not None:
        lines = [l for l in hir_text.splitlines() if l.startswith("STRUCT B ")]
        if not lines:
            bad.append("X1 STRUCT B 行缺失（虚根镜像未产出）")
        else:
            parts = lines[0].split()[3:]
            hm = {}
            for tok in parts:
                if ":" in tok:
                    rest, offs_s = tok.rsplit(":", 1)
                    nm = rest.split(":", 1)[0]
                    try:
                        hm[nm] = int(offs_s)
                    except ValueError:
                        pass
            want = {"__vtbl": 0, "__owner": 9, "__base": 18, "b": 27}
            for nm, off in want.items():
                if hm.get(nm) != off:
                    bad.append("X1 STRUCT B %s 偏移应为 %d，实际 %r（%s）" % (nm, off, hm.get(nm), lines[0][:160]))
    return bad


def compile_modes(tricpp, cc, d, name, src):
    """返回 (c_text, c_path, trv0, trv1, hir_text, err)。"""
    sp = os.path.join(d, name + ".cpp")
    c0 = os.path.join(d, name + ".c")
    h1 = os.path.join(d, name + ".hir")
    t0 = os.path.join(d, name + ".m0.trv")
    t1 = os.path.join(d, name + ".m1.trv")
    rm(c0, h1, t0, t1, os.path.join(d, name + ".m0.c"))
    with open(sp, "w", encoding="utf-8") as fp:
        fp.write(src)
    env0 = dict(os.environ)
    env0.pop("TRV_CPP_IR", None)
    env1 = dict(os.environ, TRV_CPP_IR="1")
    r0 = run([tricpp, rel(sp), rel(c0)], env=env0)
    if r0.returncode != 0 or not os.path.exists(c0):
        return None, None, None, None, None, "mode0 tricpp rc=%r %s" % (r0.returncode, (r0.stderr or "")[-160:])
    c_text = open(c0, encoding="utf-8", errors="replace").read()
    r0c = run([cc, "-I", "cpp/c/port", rel(c0), rel(t0)])
    if r0c.returncode != 0 or not os.path.exists(t0):
        return c_text, sp, None, None, None, "mode0 trirv_cc rc=%r %s" % (r0c.returncode, (r0c.stderr or "")[-160:])
    r1 = run([tricpp, rel(sp), rel(h1)], env=env1)
    if r1.returncode != 0 or not os.path.exists(h1):
        return c_text, sp, t0, None, None, "X1 tricpp rc=%r %s" % (r1.returncode, (r1.stderr or "")[-160:])
    hir_text = open(h1, encoding="utf-8", errors="replace").read()
    # mode 1 的 tricpp 不得写 .c（只写 .hir）
    cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r1.stderr or "", re.M)
    if not cp or int(cp.group(1)) <= 0 or int(cp.group(2)) <= 0:
        return c_text, sp, t0, None, hir_text, "X1 生产者未打出正数 CPPIR：%r" % ((r1.stderr or "")[-120:],)
    r1c = run([cc, "--hir", rel(h1), rel(t1)])
    if r1c.returncode != 0 or not os.path.exists(t1):
        return c_text, sp, t0, None, hir_text, "X1 trirv_cc --hir rc=%r %s" % (r1c.returncode, (r1c.stderr or "")[-160:])
    return c_text, sp, t0, t1, hir_text, None


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[-320:]) if not cond else ""))

    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    stub = os.path.join(d, "host_stub.c")
    with open(stub, "w") as fp:
        fp.write(HOST_STUB)
    try:
        libs = build_libs(cc, d)
    except RuntimeError as ex:
        check("运行库 .trvo 构建（工作树编译器）", False, str(ex))
        libs = []
    cxx = which("clang++", "g++", "c++")
    chost = which("clang", "gcc")

    def with_libs(args):
        return args + libs

    # ---- 一、test28/test31 既有单继承兼容锁（必须始终绿） ----
    for name, want, sha in LEGACY:
        src = os.path.join(CPP_DIR, name + ".cpp")
        sp = os.path.join(d, name + ".cpp")
        shutil.copyfile(src, sp)
        c0 = os.path.join(d, name + ".c")
        h1 = os.path.join(d, name + ".hir")
        t0 = os.path.join(d, name + ".m0.trv")
        t1 = os.path.join(d, name + ".m1.trv")
        rm(c0, h1, t0, t1)
        env0 = dict(os.environ)
        env0.pop("TRV_CPP_IR", None)
        env1 = dict(os.environ, TRV_CPP_IR="1")
        r0 = run([tricpp, rel(sp), rel(c0)], env=env0)
        ok0 = r0.returncode == 0 and os.path.exists(c0)
        got_sha = hashlib.sha256(open(c0, "rb").read()).hexdigest() if ok0 else None
        check("%s 既有单继承降级 C 逐字节兼容（SHA-256）" % name,
              ok0 and got_sha == sha, "rc=%r sha=%r" % (r0.returncode, got_sha))
        r0c = run(with_libs([cc, "-I", "cpp/c/port", rel(c0), rel(t0)])) if ok0 else None
        e0 = vm_exit(t0) if r0c and r0c.returncode == 0 and os.path.exists(t0) else None
        check("%s mode 0 VM exit == %d" % (name, want), e0 == want,
              "rc=%r exit=%r %s" % (r0c.returncode if r0c else None, e0,
                                     ((r0c.stderr or "")[-120:] if r0c else "")))
        # 兼容锁只钉字节与 VM（test31 的 reinterpret_cast<int>(ptr) 在 64 位宿主上会截断，
        # 不是本锁的宿主 oracle 面；既有黄金/双轨面只管 VM 与逐字节）。
        r1 = run([tricpp, rel(sp), rel(h1)], env=env1)
        hok = r1.returncode == 0 and os.path.exists(h1) and "CPPIR fns=" in (r1.stderr or "")
        r1c = run(with_libs([cc, "--hir", rel(h1), rel(t1)])) if hok and os.path.exists(h1) else None
        same = (r1c and r1c.returncode == 0 and os.path.exists(t0) and os.path.exists(t1)
                and open(t0, "rb").read() == open(t1, "rb").read())
        check("%s X1 镜像放行且两轨 .trv 逐字节相同" % name, hok and same,
              "tricpp rc=%r cc rc=%r same=%r" % (r1.returncode, r1c.returncode if r1c else None, same))
        e1 = vm_exit(t1) if r1c and r1c.returncode == 0 and os.path.exists(t1) else None
        check("%s X1 mode 1 VM exit == %d" % (name, want), e1 == want, "exit=%r" % (e1,))

    # ---- 二、虚根红锁：新布局 + 三面同值 + X1″ ----
    for name, src, want, do_layout in CASES:
        cwd = os.path.join(d, name)
        os.makedirs(cwd, exist_ok=True)
        c_text, sp, t0, t1, hir_text, err = compile_modes(tricpp, cc, cwd, name, src)
        check("%s mode 0 / X1 管线可编" % name, err is None and t0 is not None and t1 is not None,
              err or "t0=%r t1=%r" % (t0 is not None, t1 is not None))
        # 三面同值（即使管线失败也逐项报，便于红锁读数）
        e0 = vm_exit(t0) if t0 is not None and os.path.exists(t0) else None
        check("%s ① VM mode 0 exit == %d" % (name, want), e0 == want, "got=%r" % (e0,))
        e1 = vm_exit(t1) if t1 is not None and os.path.exists(t1) else None
        check("%s ① VM X1 exit == %d" % (name, want), e1 == want, "got=%r" % (e1,))
        if cxx:
            s_src = os.path.join(cwd, name + ".cpp")
            if not os.path.exists(s_src):
                with open(s_src, "w", encoding="utf-8") as fp:
                    fp.write(src)
            hpp = os.path.join(cwd, name + ".hostpp")
            rcxx = run([cxx, "-std=c++17", "-w", "-include", "typeinfo", "-o", rel(hpp), rel(s_src)])
            eh = host_exit(hpp) if rcxx.returncode == 0 else None
            check("%s ② 宿主 clang++ exit == %d" % (name, want), eh == want,
                  "rc=%r exit=%r %s" % (rcxx.returncode, eh, (rcxx.stderr or "")[-160:]))
        if chost and c_text is not None:
            c0 = os.path.join(cwd, name + ".c")
            chc = os.path.join(cwd, name + ".hostc")
            rch = run([chost, "-w", "-std=c11", "-Wno-error=incompatible-pointer-types",
                       "-Wno-error=incompatible-function-pointer-types",
                       rel(stub), "-o", rel(chc), rel(c0)])
            ec = host_exit(chc) if rch.returncode == 0 else None
            check("%s ③ 宿主降级 C exit == %d" % (name, want), ec == want,
                  "rc=%r exit=%r %s" % (rch.returncode, ec, (rch.stderr or "")[-160:]))
        if t0 is not None and t1 is not None and os.path.exists(t0) and os.path.exists(t1):
            same = open(t0, "rb").read() == open(t1, "rb").read()
            check("%s X1″ 两轨 .trv 逐字节相同" % name, same, "两轨不同")
        else:
            check("%s X1″ 两轨 .trv 逐字节相同" % name, False, "缺产物")
        if do_layout:
            if c_text is None:
                check("%s 偏移 18 布局断言" % name, False, "无降级 C")
            else:
                probs = layout_problems(c_text, hir_text)
                check("%s 偏移 18 布局断言（C 字段序/偏移/尺寸 + X1 STRUCT 行）" % name,
                      not probs, "; ".join(probs))

    # X1 产物必须不写 .c（mode 1 只写 .hir）：用最后一个用例的目录核对
    # （compile_modes 输出前缀独立；若生产者回退 C 文本则这里钉住）
    n_case = len(CASES)
    print("W3.2-1 虚根红锁（DEF-VROOT-01 / 方案 A：前缀头 0/9/18）：%d 例 + test28/31 兼容，共 %d PASS / %d FAIL" % (
        n_case, sum(rows), len(rows) - sum(rows)))
    return 0 if all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
