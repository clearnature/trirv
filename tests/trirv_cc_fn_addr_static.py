#!/usr/bin/env python3
"""trirv_cc 函数地址作静态初值门禁（M2-3a B4，2026-12-07）。

背景：`static int (*fp)(int) = f;` 此前被拒（「函数地址作数据初值暂不支持」）。原因是函数地址到汇编结束才
最终确定——窥孔优化会前移标签、导入单元的代码后拼——数据区在 gen_glob_data 时写不出这个值。本批让它记一条
指向函数名的重定位：数据里先写 0，汇编之后按标签地址回填；TRVO 线格式不变（RELOC <偏移> <符号名> <加数>），
引用导入单元里 static 函数的记录随 FUNC 记录一起改名。单元内与跨单元同一条路。

契约：单单元的每个程序先在宿主编译器上编译运行取正确值（期望值入库时宿主实测，每次运行再对宿主复核），再要求
trirv_cc 接受它、产物在 VM 上的退出码与宿主相同。跨单元的程序：宿主把两个源文件一起编译链接取正确值；
trirv_cc 先把库单元导出成 .trvo，主单元 `-l` 它链接，退出码须与宿主相同。

覆盖：
  - 单单元：函数指针、函数指针数组（含二维、指定初始化器、空槽）、函数类型别名的指针、&f、强转、
    块作用域 static、先见原型后见定义、结构体成员、与对象地址初值混排、指向函数指针的指针。
  - 跨单元：库单元里的 static 函数与导出的函数指针表；库单元的表引用另一个单元的函数（转发闭包：
    主单元只链前者）。
  - 诊断：被引用的函数最终没有定义——宿主链接失败，trirv_cc 报错退出、不留产物。
  - 已登记的差异：函数地址参与算术（f + 1）。宿主 clang 当扩展收（运行值不确定），trirv_cc 诚实拒绝。

编译器 = trirv_cc（宿主 gcc 构建），产物交 VM 运行。TRV_CC_BIN 可换成别的编译器二进制（对基线跑红用）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

PRELUDE = """static int f1(int x){ return x + 1; }
static int f2(int x){ return x * 2; }
static int add(int a, int b){ return a + b; }
static int sub(int a, int b){ return a - b; }
static int mul(int a, int b){ return a * b; }
"""

# (名字, 期望的进程退出码【入库时宿主编译器实测；每次运行再对宿主复核】, 源码正文[, 诊断负例必含的报错片段])
CASES = [
    ("fnptr_static_init", 2,
     "static int (*fp)(int) = f1;\n"
     "int main(void){ return fp(1); }"),
    ("fnptr_array", 2,
     "static int (*tab[2])(int) = {f1, f2};\n"
     "int main(void){ return tab[1](tab[0](0)); }"),
    ("typedef_fn_type", 8,
     "typedef int F(int);\n"
     "static F *fp = f2;\n"
     "int main(void){ return fp(4); }"),
    ("addr_of_function", 2,
     "static int (*fp)(int) = &f1;\n"
     "int main(void){ return fp(1); }"),
    ("cast_function", 2,
     "static int (*fp)(int) = (int (*)(int))f1;\n"
     "int main(void){ return fp(1); }"),
    ("typedef_fnptr_array", 16,
     "typedef int (*F)(int);\n"
     "static F tab[2] = {f2, f1};\n"
     "int main(void){ return tab[0](5) + tab[1](5); }"),
    ("block_scope_static", 2,
     "int main(void){ static int (*fp)(int) = f1; return fp(1); }"),
    ("prototype_then_definition", 2,
     "static int late(int x);\n"
     "static int (*fp)(int) = late;\n"
     "int main(void){ return fp(1); }\n"
     "static int late(int x){ return x + 1; }"),
    ("array_with_null_slot", 6,
     "static int (*tab[2])(int) = {f1, 0};\n"
     "int main(void){ return tab[0](4) + (tab[1] == 0); }"),
    ("array_designated", 12,
     "static int (*tab[3])(int) = {[1] = f2, [2] = f1};\n"
     "int main(void){ return (tab[0] == 0) + tab[1](5) + tab[2](0); }"),
    ("array_2d", 12,
     "static int (*tab[2][2])(int) = {{f1, f2}, {f2, f1}};\n"
     "int main(void){ return tab[1][0](3) + tab[0][1](3); }"),
    ("struct_member", 5,
     "struct S { int (*f)(int); int k; };\n"
     "static struct S s = {f1, 3};\n"
     "int main(void){ return s.f(1) + s.k; }"),
    ("nested_struct_member", 7,
     "struct In { int (*f)(int); };\n"
     "struct Out { struct In in; int k; };\n"
     "static struct Out o = {{f1}, 4};\n"
     "int main(void){ return o.in.f(2) + o.k; }"),
    ("mixed_with_object_address", 6,
     "static int a = 5;\n"
     "static int *p = &a;\n"
     "static int (*fp)(int) = f1;\n"
     "int main(void){ return *p + fp(0); }"),
    ("ptr_to_fnptr", 5,
     "static int (*fp)(int) = f1;\n"
     "static int (**pp)(int) = &fp;\n"
     "int main(void){ (*pp)(2); return (*pp)(4); }"),
    ("same_function_two_slots", 3,
     "static int (*tab[3])(int) = {f1, 0, f1};\n"
     "int main(void){ return (tab[2](1) == 2) + (tab[1] == 0) + (tab[0] == tab[2]); }"),
    ("direct_and_indirect_call", 8,
     "static int (*fp)(int) = f2;\n"
     "int main(void){ return f2(1) + fp(3); }"),
    ("binary_ops_table", 30,
     "static int (*ops[3])(int, int) = {add, sub, mul};\n"
     "int main(void){ return ops[0](9, 3) + ops[1](9, 3) * 2 + ops[2](9, 3) % 7; }"),
    ("table_dispatch_in_loop", 8,
     "static int (*ops[2])(int, int) = {mul, add};\n"
     "int main(void){ int r = 1; for(int i = 0; i < 2; i++) r = ops[i % 2](r, 4); return r; }"),
    ("local_init_unchanged", 7,
     "int main(void){ int (*g)(int) = f1; return g(6); }"),
    # ---- 诊断 ----
    ("NEG_undefined_function", None,
     "extern int ext(int);\n"
     "static int (*fp)(int) = ext;\n"
     "int main(void){ return fp(1); }",
     "undefined reference"),
    # ---- 已登记的差异：宿主把函数指针算术当扩展收（值不确定），trirv_cc 诚实拒绝 ----
    ("DIFF_function_address_arithmetic", None,
     "static int (*fp)(int) = f1 + 1;\n"
     "int main(void){ return fp(1); }",
     "暂不支持"),
]

# 跨单元：(名字, 期望的进程退出码, 库单元源码[, 库单元额外 -l 的库], 主单元源码)
MULTI = [
    ("unit_table_of_static_functions", 31,
     """static int u1(int x){ return x + 1; }
static int u2(int x){ return x * 2; }
int (*tab[2])(int) = {u1, u2};
static int (*local)(int) = u2;
int call_local(int x){ return local(x); }
int call_tab(int i, int x){ return tab[i](x); }
""",
     [],
     """extern int (*tab[2])(int);
int call_tab(int i, int x);
int call_local(int x);
static int own(int x){ return x * 3; }
static int (*fp)(int) = own;
int main(void){ return call_tab(1, call_tab(0, 3)) + tab[0](9) + call_local(5) + fp(1); }
"""),
    ("forward_closure_table_references_other_unit", 10,
     """extern int b1(int x);
static int a1(int x){ return x * 3; }
int (*tab[2])(int) = {a1, b1};
""",
     ["b_unit"],
     """extern int (*tab[2])(int);
int main(void){ return tab[0](2) + tab[1](2); }
"""),
    ("table_imported_from_unit_without_static", 13,
     """int p1(int x){ return x + 4; }
static int p2(int x){ return x * 2; }
int (*tab[2])(int) = {p1, p2};
""",
     [],
     """extern int (*tab[2])(int);
int main(void){ return tab[0](5) + tab[1](2); }
"""),
]
MULTI_LIBS = {
    "b_unit": "int b1(int x){ return x + 2; }\n",
}


def run(cmd, timeout=180):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    rc, msg = run([VM, trv], 60)
    if "exit=" not in msg:
        return None
    return int(msg.split("exit=")[-1].split()[0]) & 0xff


def host_oracle(cc, srcs, exe):
    """宿主编译器把若干源文件一起编译链接并运行，返回进程退出码（合法 C 的正确值）。"""
    rc, msg = run([cc, "-std=c23", "-w", "-o", exe] + list(srcs), 120)
    if rc != 0:
        return None, msg.strip()[-160:]
    r = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True, timeout=60)
    return r.returncode & 0xff, ""


def main():
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:260]))

    def put(name, text):
        p = os.path.join(d, name)
        with open(p, "w") as fp:
            fp.write(text)
        return p

    npos = nneg = nmulti = ndiff = 0
    for ent in CASES:
        name, want, body = ent[0], ent[1], ent[2]
        needle = ent[3] if len(ent) > 3 else ""
        s = put("fas_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        if name.startswith("DIFF_"):
            # 已登记的差异：trirv_cc 诚实拒绝、不留产物；宿主的裁决只记录
            ndiff += 1
            hval, _ = host_oracle(HOSTCC, [s], s[:-2] + ".host")
            rc, msg = run([cc, s, trv])
            check("差异 %s：trirv_cc 诚实拒绝、不留产物（宿主%s）" % (name[5:], "收" if hval is not None else "拒"),
                  rc != 0 and not os.path.exists(trv) and needle in msg,
                  "rc=%r msg=%r" % (rc, msg.strip()[-240:]))
            continue
        if name.startswith("NEG_"):
            # 诊断用例：宿主也得不到可运行的程序（编译期或链接期拒绝），trirv_cc 报错退出、不留产物
            nneg += 1
            hval, _ = host_oracle(HOSTCC, [s], s[:-2] + ".host")
            check("负例 %s：宿主也拒绝（非法 C 或链接失败）" % name[4:], hval is None, "宿主收了: %r" % hval)
            rc, msg = run([cc, s, trv])
            check("负例 %s：trirv_cc 报错退出、不留产物" % name[4:],
                  rc != 0 and not os.path.exists(trv) and needle in msg,
                  "rc=%r msg=%r" % (rc, msg.strip()[-240:]))
            continue
        npos += 1
        hval, herr = host_oracle(HOSTCC, [s], s[:-2] + ".host")
        check("正例 %s：宿主 oracle = %s" % (name, want), hval == want,
              "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        got = vm_exit(trv) if rc == 0 else None
        check("正例 %s：trirv_cc 编译并在 VM 里得 %s" % (name, want), rc == 0 and got == hval,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    # ---- 跨单元：库单元导出 .trvo，主单元 -l 链接 ----
    libpath = {}
    for lname, lsrc in MULTI_LIBS.items():
        src = put("fas_%s.c" % lname, lsrc)
        out = src[:-2] + ".trvo"
        if os.path.exists(out):
            os.remove(out)
        rc, msg = run([cc, src, out])
        libpath[lname] = out
        check("跨单元 前置库 %s.trvo 导出" % lname, rc == 0 and os.path.exists(out), msg.strip()[-240:])
    for name, want, lib, extra, main_src in MULTI:
        nmulti += 1
        lsrc = put("fas_%s_lib.c" % name, lib)
        msrc = put("fas_%s_main.c" % name, main_src)
        ltrvo = lsrc[:-2] + ".trvo"
        trv = msrc[:-2] + ".trv"
        for p in (ltrvo, trv):
            if os.path.exists(p):
                os.remove(p)
        hval, herr = host_oracle(HOSTCC, [lsrc, msrc] + [put("fas_%s.c" % e, MULTI_LIBS[e]) for e in extra],
                                 msrc[:-2] + ".host")
        check("跨单元 %s：宿主 oracle = %s" % (name, want), hval == want, "宿主 %r %s" % (hval, herr))
        cmd = [cc, lsrc, ltrvo] + sum([["-l", libpath[e]] for e in extra], [])
        rc, msg = run(cmd)
        check("跨单元 %s：库单元导出 .trvo" % name, rc == 0 and os.path.exists(ltrvo), "rc=%r %s" % (rc, msg.strip()[-240:]))
        if rc == 0:
            nrec = 0
            with open(ltrvo, "r", errors="replace") as fp:
                nrec = sum(1 for ln in fp if ln.startswith("RELOC "))
            check("跨单元 %s：.trvo 里带 RELOC 记录（线格式不变）" % name, nrec >= 1, "RELOC 记录数 %d" % nrec)
        rc, msg = run([cc, msrc, trv, "-l", ltrvo])
        got = vm_exit(trv) if rc == 0 else None
        check("跨单元 %s：主单元 -l 链接并在 VM 里得 %s" % (name, want), rc == 0 and got == hval,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    print("trirv_cc 函数地址作静态初值（运行期对拍宿主）：正例 %d / 负例 %d / 已登记差异 %d / 跨单元 %d，共 %d PASS / %d FAIL"
          % (npos, nneg, ndiff, nmulti, ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
