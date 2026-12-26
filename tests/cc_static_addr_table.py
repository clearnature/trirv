#!/usr/bin/env python3
"""trirv_cc 静态初始化表里的地址值门禁（M2-3b，2026-12-07）。

背景（两处静默错编，都是给「数组别名 / 指向多维数组的指针」写探针时撞出来的）：
  1. 静态指针数组的初始化表里写裸数组名 / 结构体名（`static char *names[2] = {buf1, buf2};`）：
     init_encode 只把符号名经 addrsym 交给调用方，由调用方在**对象首地址**补一条重定位——只有首元素拿到
     地址（而且是最后那个名字），其余元素是 0。`{v, v}` 得到 {v, 0}，`{v, w}` 得到 {w, 0}。
     带 `&` 或带加减的写法（`&a`、`v + 1`）走常量折叠一支，逐元素记重定位，一直是对的。
  2. 「指向数组的指针」数组的初始化式（`int (*b[2])[6] = {v, v + 1};`）：init_list_expand 用
     array_elem / array_count 取元素类型，按第一个 '[' 拆串，把 int[6]*[2] 的元素类型取成 int*[2]，
     第 2 项起存错位置。现在取「结尾那段连续维度组的第一组」。

契约：每个程序先在宿主编译器上编译运行取正确值（期望值入库时宿主实测，每次运行再对宿主复核），再要求
trirv_cc 接受它、产物在 VM 上的退出码与宿主相同。地址不能直接拿宿主比对（指针 9 tryte 对 8 字节），
所以每个程序只返回「等于 / 不等于」拼成的位。

覆盖：
  - 静态表：裸数组名（两个 / 三个 / 与 w 交错）、裸名与地址算术混排、不同符号交错、`&` 写法（回归）、
    指向数组的指针表（`&m` 写法、裸名、二维别名）、二维指针表、结构体里两个地址成员、
    结构体数组成员里的地址、指定初始化器与空表、块作用域 static、const 限定。
  - 运行期（局部对象）初始化式：指向数组的指针数组（裸名在前 / 在后、三个元素、指定初始化器、空槽）、
    结构体里的指向数组的指针成员。
  - 跨单元：库单元导出的表（.trvo）里写裸数组名、地址算术、指向数组的指针、结构体里的地址成员，主单元
    `-l` 它链接——重定位随 TRVO 线格式走（RELOC <偏移> <符号名> <加数>）。
  - 诊断：表里写了标量对象的名字（值不是常量表达式）——宿主也拒绝，trirv_cc 报错、不留产物。

编译器 = trirv_cc（宿主 gcc 构建），产物交 VM 运行。TRV_CC_BIN 可换成别的编译器二进制（对基线跑红用）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

PRELUDE = """static int v[6];
static int w[6];
static int a, b, c;
"""

# (名字, 期望的进程退出码【入库时宿主编译器实测；每次运行再对宿主复核】, 源码正文[, 诊断负例必含的报错片段])
CASES = [
    # ---- 静态表：裸数组名 ----
    ("static_bare_array_names", 3,
     "static char buf1[4], buf2[4];\nstatic char *names[2] = {buf1, buf2};\n"
     "int main(void){ return (names[0] == buf1) + (names[1] == buf2) * 2; }"),
    ("static_bare_name_twice", 3,
     "static int *p[2] = {v, v};\n"
     "int main(void){ return (p[0] == v) + (p[1] == v) * 2; }"),
    ("static_bare_name_three", 7,
     "static int *p[3] = {v, v, v};\n"
     "int main(void){ return (p[0] == v) + (p[1] == v) * 2 + (p[2] == v) * 4; }"),
    ("static_bare_then_arith", 7,
     "static int *p[3] = {v, v + 1, v + 1};\n"
     "int main(void){ return (p[0] == v) + (p[1] == v + 1) * 2 + (p[2] == v + 1) * 4; }"),
    ("static_arith_then_bare", 7,
     "static int *p[3] = {v + 1, v + 1, v};\n"
     "int main(void){ return (p[0] == v + 1) + (p[1] == v + 1) * 2 + (p[2] == v) * 4; }"),
    ("static_offset_then_bare", 3,
     "static int *p[2] = {v + 2, v};\n"
     "int main(void){ return (p[0] == v + 2) + (p[1] == v) * 2; }"),
    ("static_alternating_symbols", 7,
     "static int *p[3] = {w, v, w};\n"
     "int main(void){ return (p[0] == w) + (p[1] == v) * 2 + (p[2] == w) * 4; }"),
    ("static_two_symbols_four_slots", 15,
     "static int *p[4] = {v, w, v, w};\n"
     "int main(void){ return (p[0] == v) + (p[1] == w) * 2 + (p[2] == v) * 4 + (p[3] == w) * 8; }"),
    ("static_bare_pair_then_other", 7,
     "static int *p[3] = {v, v, w};\n"
     "int main(void){ return (p[0] == v) + (p[1] == v) * 2 + (p[2] == w) * 4; }"),
    # ---- 静态表：回归（这些写法此前就是对的）----
    ("static_addr_of_scalars", 7,
     "static int *p[3] = {&a, &b, &c};\n"
     "int main(void){ return (p[0] == &a) + (p[1] == &b) * 2 + (p[2] == &c) * 4; }"),
    ("static_addr_of_elements", 7,
     "static int *p[3] = {&v[0], &v[0], &v[0]};\nstatic int *q[3] = {&v[2], &v[2], &v[2]};\n"
     "int main(void){ return (p[0] == v) + (p[1] == v) * 2 + (q[2] == v + 2) * 4; }"),
    ("static_addr_mixed_with_bare", 7,
     "static int *p[3] = {&v[0], v, &v[3]};\n"
     "int main(void){ return (p[0] == v) + (p[1] == v) * 2 + (p[2] == v + 3) * 4; }"),
    # ---- 静态表：`&` 写法（回归）、指向数组的指针 ----
    ("static_addr_of_structs", 3,
     "struct S { int x; };\nstatic struct S s1, s2;\nstatic struct S *t[2] = {&s1, &s2};\n"
     "int main(void){ return (t[0] == &s1) + (t[1] == &s2) * 2; }"),
    ("static_ptr_to_array_addr_form", 3,
     "static int m1[3], m2[3];\nstatic int (*mp[2])[3] = {&m1, &m2};\n"
     "int main(void){ return (mp[0] == &m1) + (mp[1] == &m2) * 2; }"),
    ("static_ptr_to_array_bare_form", 3,
     "static int m1[3], m2[3];\nstatic int (*mq[2])[3] = {m1, m2};\n"
     "int main(void){ return (mq[0] == &m1) + (mq[1] == &m2) * 2; }"),
    ("static_ptr_to_array_arith", 3,
     "static int (*k[2])[6] = {v, v + 2};\n"
     "int main(void){ return (k[0] == v) + (k[1] == v + 2) * 2; }"),
    ("static_ptr_to_2d_array_table", 31,
     "typedef int (*PA)[2][3];\nstatic int m[3][2][3];\n"
     "static PA tab[2] = {m, m + 2};\nstatic PA tab2[3] = {m + 2, m, m + 1};\n"
     "int main(void){ return (tab[0] == m) + (tab[1] == m + 2) * 2 + (tab2[0] == m + 2) * 4\n"
     "  + (tab2[1] == m) * 8 + (tab2[2] == m + 1) * 16; }"),
    # ---- 静态表：二维、结构体成员、指定初始化器、块作用域、const ----
    ("static_2d_pointer_table", 15,
     "static int *p[2][2] = {{v, v}, {v, v}};\n"
     "int main(void){ return (p[0][0] == v) + (p[0][1] == v) * 2 + (p[1][0] == v) * 4 + (p[1][1] == v) * 8; }"),
    ("static_struct_two_address_members", 3,
     "struct S { int *x; int *y; };\nstatic struct S s = {v, v};\n"
     "int main(void){ return (s.x == v) + (s.y == v) * 2; }"),
    ("static_struct_array_address_members", 7,
     "struct S { int id; int *p; };\nstatic struct S g[2] = {{1, v}, {2, v + 1}};\n"
     "int main(void){ return (g[0].p == v) + (g[1].p == v + 1) * 2 + (g[1].id == 2) * 4; }"),
    ("static_designated_and_empty", 7,
     "static int *p[2] = {[1] = v + 1, [0] = w};\nstatic int *z[2] = {};\nstatic int *y[2] = {v};\n"
     "int main(void){ return (p[0] == w) + (p[1] == v + 1) * 2 + (z[0] == 0 && z[1] == 0) * 4; }"),
    ("block_scope_static_table", 7,
     "int main(void){ static int *p[3] = {v, v, w};\n"
     "  return (p[0] == v) + (p[1] == v) * 2 + (p[2] == w) * 4; }"),
    ("static_const_pointer_table", 3,
     "static char buf1[4], buf2[4];\nstatic const char *const names[2] = {buf1, buf2};\n"
     "int main(void){ return (names[0] == buf1) + (names[1] == buf2) * 2; }"),
    ("static_table_read_in_loop", 7,
     "static int *tab[3] = {v, w, v};\n"
     "int main(void){ int r = 0; for(int i = 0; i < 3; i++) r = r * 2 + (tab[i] != 0); return r; }"),
    # ---- 运行期（局部对象）的初始化式：指向数组的指针数组 ----
    ("local_ptr_to_array_array", 63,
     "int main(void){\n"
     "  int (*a[3])[6] = {v, v + 1, v + 1};\n  int (*b[2])[6] = {v, v + 1};\n  int (*c[2])[6] = {v + 1, v + 2};\n"
     "  int (*d[2])[6] = {v + 2, v + 1};\n  int (*e[2])[6] = {v, v};\n  int (*k[3])[6] = {v, v, v + 2};\n"
     "  return (a[1] == v + 1 && a[2] == v + 1) + (b[1] == v + 1) * 2 + (c[0] == v + 1 && c[1] == v + 2) * 4\n"
     "    + (d[0] == v + 2 && d[1] == v + 1) * 8 + (e[0] == v && e[1] == v) * 16\n"
     "    + (k[0] == v && k[1] == v && k[2] == v + 2) * 32; }"),
    ("local_ptr_to_2d_array_table", 15,
     "typedef int (*PA)[2][3];\nstatic int m[3][2][3];\n"
     "int main(void){ PA a[2] = {m, m + 2}; PA c[2] = {m + 2, m}; PA e[3] = {m, m + 1, m + 2};\n"
     "  return (a[0] == m && a[1] == m + 2) + (c[0] == m + 2 && c[1] == m) * 2\n"
     "    + (e[0] == m && e[1] == m + 1 && e[2] == m + 2) * 4 + (sizeof(a) == 2 * sizeof(PA)) * 8; }"),
    ("local_ptr_to_array_designated", 15,
     "int main(void){\n"
     "  int (*b[4])[6] = {v, &w, 0, v + 1};\n  int (*q[2])[6] = {[1] = v + 1, [0] = w};\n"
     "  int (*z[2])[6] = {}; int (*y[2])[6] = {v};\n"
     "  return (b[0] == v && b[1] == w && b[2] == 0 && b[3] == v + 1) + (q[0] == w && q[1] == v + 1) * 2\n"
     "    + (z[0] == 0 && z[1] == 0) * 4 + (y[0] == v && y[1] == 0) * 8; }"),
    ("local_struct_ptr_to_array_member", 3,
     "struct S { int id; int (*p)[6]; };\n"
     "int main(void){ struct S s[2] = {{1, &v}, {2, v + 1}}; struct S t = {3, v + 2};\n"
     "  return (s[0].p == v && s[1].p == v + 1 && s[0].id == 1) + (t.p == v + 2 && t.id == 3) * 2; }"),
    ("local_plain_pointer_array", 7,
     "int main(void){ int *p[3] = {v, v, w};\n"
     "  return (p[0] == v) + (p[1] == v) * 2 + (p[2] == w) * 4; }"),
    # ---- 诊断 ----
    # ---- 跨单元：(名字, 期望的进程退出码, 库单元源码, 主单元源码) ----
    ("xu_exported_address_tables", 255,
     """char buf1[4], buf2[4];
int nums[4];
char *names[2] = {buf1, buf2};
int *pn[3] = {nums, nums + 1, nums};
int (*pq[2])[4] = {&nums, nums};
struct S { int *a; int *b; };
struct S st = {nums, nums + 2};
""",
     """extern char buf1[4], buf2[4];
extern int nums[4];
extern char *names[2];
extern int *pn[3];
extern int (*pq[2])[4];
struct S { int *a; int *b; };
extern struct S st;
int main(void){
  return (names[0] == buf1) + (names[1] == buf2) * 2 + (pn[0] == nums) * 4 + (pn[1] == nums + 1) * 8
       + (pq[0] == &nums) * 16 + (st.a == nums) * 32 + (st.b == nums + 2) * 64 + (pn[2] == nums) * 128;
}
"""),
    ("NEG_scalar_value_in_table", None,
     "static int scalar = 1;\nstatic int *p[2] = {&scalar, scalar};\nint main(void){ return 0; }",
     "非常量"),
]


def run(cmd, timeout=180):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    rc, msg = run([VM, trv], 60)
    if "exit=" not in msg:
        return None
    return int(msg.split("exit=")[-1].split()[0]) & 0xff


def host_oracle(cc, src, *rest):
    """宿主编译器编译并运行同一份源码（跨单元时 main 源文件在前一个参数里，见调用处），返回进程退出码。"""
    srcs = [src] + list(rest[:-1]); exe = rest[-1]
    # 部分正例故意使用旧 Clang 宽容的 数组名 -> 指向数组的指针 初始化（TriRV 同样接受）；
    # Clang 23 默认 error，这里仅对 fixture oracle 降级（负例仍由宿主拒绝检查保证）。
    rc, msg = run([cc, "-std=c23", "-w", "-Wno-error=incompatible-pointer-types",
                   "-o", exe] + srcs, 120)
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

    npos = nneg = nmulti = 0
    for ent in CASES:
        name, want, body = ent[0], ent[1], ent[2]
        needle = ent[3] if len(ent) > 3 else ""
        s = put("sat_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        if name.startswith("xu_"):
            # 跨单元：宿主把两个源文件一起编译链接取正确值；trirv_cc 先把库单元导出成 .trvo，主单元 -l 它链接
            nmulti += 1
            lib = put("sat_%s_lib.c" % name, ent[2]); main_src = put("sat_%s_main.c" % name, ent[3])
            trvo = lib[:-2] + ".trvo"
            if os.path.exists(trvo):
                os.remove(trvo)
            hval, herr = host_oracle(HOSTCC, lib, main_src, s[:-2] + ".host")
            check("跨单元 %s：宿主 oracle = %s" % (name, want), hval == want, "宿主 %r %s" % (hval, herr))
            rc, msg = run([cc, os.path.relpath(lib, ROOT), os.path.relpath(trvo, ROOT)])
            if rc == 0:
                rc, msg = run([cc, os.path.relpath(main_src, ROOT), os.path.relpath(trv, ROOT), "-l", os.path.relpath(trvo, ROOT)])
            got = vm_exit(trv) if rc == 0 and os.path.exists(trv) else None
            check("跨单元 %s：trirv_cc 导出 .trvo、主单元链接，VM 里得 %s" % (name, want), got == hval,
                  "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))
            continue
        if name.startswith("NEG_"):
            # 诊断用例：必须是宿主也拒绝的非法 C；trirv_cc 报错（带指定片段）、不留产物
            nneg += 1
            hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
            check("负例 %s：宿主也拒绝（非法 C）" % name[4:], hval is None, "宿主收了: %r" % hval)
            rc, msg = run([cc, s, trv])
            check("负例 %s：trirv_cc 报错退出、不留产物" % name[4:],
                  rc != 0 and not os.path.exists(trv) and needle in msg,
                  "rc=%r msg=%r" % (rc, msg.strip()[-240:]))
            continue
        npos += 1
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("正例 %s：宿主 oracle = %s" % (name, want), hval == want, "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        got = vm_exit(trv) if rc == 0 else None
        check("正例 %s：trirv_cc 编译并在 VM 里得 %s" % (name, want), rc == 0 and got == hval,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    print("trirv_cc 静态初始化表里的地址值（运行期对拍宿主）：正例 %d / 负例 %d / 跨单元 %d，共 %d PASS / %d FAIL"
          % (npos, nneg, nmulti, ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
