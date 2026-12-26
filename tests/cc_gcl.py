#!/usr/bin/env python3
"""LOCK-GLOB-CL-01（批 4 / DEF-GLOB-CL-01）：文件作用域复合字面量真落地。

用户 2026-12-11 裁决口径：**真落地**，不是「只取消报错」。
理由：明拒发生在全局初值编码（s_static 失败即 exit(2)），若只去掉报错就必须给全局写点
什么——写零就是**静默错值**，比明拒更坏。合法 C 不许被拒，但产物必须正确。

C11 6.5.2.5p5：文件作用域的复合字面量有**静态存储期**。
- `struct S g = (struct S){1,2};`  按值：剥成目标类型的初始化列表，走既有静态展开路；
- `struct S *p = &(struct S){1,2};` 取址：在全局区建匿名对象（`__gcl_N`），p 的地址初值
  记一条指向它的重定位——块作用域的帧内 sret 缓冲在这里不可用（文件作用域没有帧）。

覆盖：7 个自写形态 + c-testsuite 00149/00150 两个真用例（VM 实跑退出码），
嵌套匿名对象 / 字符串成员 / 布局漂移下的重定位 / TRVO 导出导入，反面形态继续明拒，
以及 4 例变异红自证——每例先验「变异真生效」再验「旧行为/错值被报出」。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
import _ccsrc
import _trvio
from _build_cache import HOSTCC, build_host_cc, HOST_STDCKDINT_INC

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")
CC_STATE = os.path.join(ROOT, "cc", "cg", "be_cg_state.c")
CC_RECORD = os.path.join(ROOT, "cc", "cg", "be_cg_record_emit.c")
CC_FE = os.path.join(ROOT, "cc", "fe_c", "fe_c.c")

ok = 0
bad = 0


def check(name, cond, detail=""):
    global ok, bad
    if cond:
        ok += 1
    else:
        bad += 1
        print("  FAIL %s%s" % (name, ("  <<< " + str(detail)[-260:]) if detail else ""))


MATRIX = [
    ("scalar_cl",
     'char g = (char){300};\n'
     'int main(void){ return g; }\n', 57),                       # 9 trit = 243，300-243=57
    ("struct_cl",
     'struct S { int x; int y; };\n'
     'struct S g = (struct S){3,4};\n'
     'int main(void){ return g.x+g.y; }\n', 7),
    ("array_cl",
     'int a[3] = (int[3]){1,2,3};\n'
     'int main(void){ return a[0]+a[2]; }\n', 4),
    ("addr_cl",
     'struct S { int x; };\n'
     'struct S *p = &(struct S){7};\n'
     'int main(void){ return p->x; }\n', 7),
    ("desig_cl",
     'struct S { int x; int y; };\n'
     'struct S g = (struct S){.y=2,.x=1};\n'
     'int main(void){ return g.x+g.y; }\n', 3),
    ("nested_cl",
     'struct S { int x; };\n'
     'struct T { struct S s; int y; };\n'
     'struct T g = (struct T){ .s = (struct S){5}, .y=6 };\n'
     'int main(void){ return g.s.x+g.y; }\n', 11),
    ("two_anon",
     'struct S { int x; };\n'
     'struct S *p = &(struct S){7}, *q = &(struct S){11};\n'
     'int main(void){ return p->x+q->x; }\n', 18),
    ("nested_anon",
     'struct T { int v; };\n'
     'struct S { struct T *t; };\n'
     'struct S *p = &(struct S){&(struct T){9}};\n'
     'int main(void){ return p->t->v; }\n', 9),
    ("str_member",
     'struct S { char *s; };\n'
     'struct S *p = &(struct S){"ab"};\n'
     'int main(void){ return p->s[0]; }\n', 97),
    ("reloc_shift",
     'char pad[500];\n'
     'struct S { int a; int b; };\n'
     'struct S *p = &(struct S){3,4};\n'
     'int main(void){ return p->a+p->b; }\n', 7),
    ("block_cl",
     'struct S { int x; };\n'
     'int main(void){ struct S s = (struct S){9}; return s.x; }\n', 9),
    ("anon_global_count",
     'struct S { int x; };\n'
     'struct S *p = &(struct S){21};\n'
     'char pad[9];\n'
     'int main(void){ return p->x; }\n', 21),
]

# 非常量成员：必须继续明拒，绝不静默写零
NEG = [
    ("neg_call",
     'int f(void){ return 1; }\n'
     'struct S { int x; };\n'
     'struct S *p = &(struct S){f()};\n'
     'int main(void){ return p->x; }\n'),
    ("neg_var",
     'int x = 3;\n'
     'int *p = &(int){x};\n'
     'int main(void){ return *p; }\n'),
]


def run_cc(cc, sp, tp, env_extra=None, extra=None):
    e = {k: v for k, v in os.environ.items()
         if k not in ("TRV_VERIFY_L3", "TRV_VERIFY_REPORT", "TRV_DECL_MIX_STRICT")}
    if env_extra:
        e.update(env_extra)
    return subprocess.run([cc, sp, tp] + (extra or []), env=e, capture_output=True,
                          text=True, cwd=ROOT, timeout=180)


def report_of(cc, sp, tp):
    r = run_cc(cc, sp, tp, {"TRV_VERIFY_REPORT": "1"})
    for line in (r.stderr + r.stdout).splitlines():
        if "HIRV calls=" in line:
            m = re.search(r"gcl=(\d+)", line)
            return (int(m.group(1)) if m else None), r
    return None, r


def main():
    cc = build_host_cc()
    cc_text = _ccsrc.read_unity(CC_SRC)
    fe_text = open(CC_FE, encoding="utf-8").read()
    state_text = open(CC_STATE, encoding="utf-8").read()
    src_text = _ccsrc.read_unity(CC_SRC)
    rd = os.path.join(ROOT, "tmp", "gcl")
    shutil.rmtree(rd, ignore_errors=True)
    os.makedirs(rd, exist_ok=True)

    # ---------------- A 组：静态判据 ----------------
    check("A gcl_lower_globals 存在且在 assign_glob_addrs 之前调用",
          "static void gcl_lower_globals(void){" in src_text
          and re.search(r"gcl_lower_globals\(\);.*?assign_glob_addrs\(\);", src_text, re.S)
          is not None)
    m = re.search(r"static Node \*gcl_lower_walk\(Node \*n\)\{(.*?)\n\}", src_text, re.S)
    body = m.group(1) if m else ""
    check("A 取址形态识别 N_ADDR 与 N_UN '&' 两种形态",
          "n->k==N_ADDR" in body and 'strcmp(n->s,"&")' in body)
    check("A 取址形态只在操作数是 N_COMPOUND 时触发",
          "n->e->k==N_COMPOUND" in body)
    check("A 匿名对象用 type_size 定尺寸、global_add 进统一全局表",
          "type_size(ct)" in body and "global_add(nm," in body)
    check("A 匿名对象名唯一（global_find 循环查重）",
          "__gcl_%d" in body and "global_find(nm)" in body)
    check("A 取址形态换成 N_VAR（留给既有重定位通路），不是直接写地址",
          "nnew(N_VAR)" in body and "v->s=strdup(nm)" in body)
    check("A 匿名对象自己的初值也会被下降（动态上界 NGLOB）",
          re.search(r"for\(int i=0;i<SYM\.NGLOB;i\+\+\) SYM\.GLOBS\[i\]\.init=gcl_lower_walk", src_text)
          is not None)
    check("A 按值形态在 init_encode 里剥开（N_COMPOUND 分支）",
          re.search(r"if\(init->k==N_COMPOUND\)\{", src_text) is not None)
    check("A 剥开时用复合字面量自己的语义类型，并继承 P5 复数上下文",
          "Type *ct=expr_type_adt(init);" in src_text
          and "Type *ca=ct?ct:adt;" in src_text
          and "init_encode(ca,init->e,d,size,strinit,cxinit);" in src_text)
    check("A 报告字段 gcl 存在（计数而非诊断）", " declmix=%d gcl=%d" in src_text)
    check("A 类型串走 ty_print 驻点（bridge 棘轮保持 0）",
          "char *ts=ty_print(ct)" in body and "type_to_string" not in body)

    # ---------------- B 组：形态矩阵（编译 + VM 实跑） ----------------
    for name, code, want in MATRIX:
        sp = os.path.join(rd, name + ".c")
        tp = os.path.join(rd, name + ".trv")
        with open(sp, "w") as fp:
            fp.write(code)
        r = run_cc(cc, sp, tp)
        if r.returncode != 0:
            check("B %s 能编" % name, False, (r.stderr or r.stdout)[-220:])
            continue
        check("B %s 能编" % name, True)
        try:
            v = _trvio.run_vm(tp, max_steps=300000)
            got = getattr(v, "exit_code", None)
        except Exception as e:                      # noqa: BLE001
            check("B %s 能在 VM 上跑" % name, False, e)
            continue
        check("B %s 语义正确（exit=%s，期望 %d）" % (name, got, want), got == want, got)

    # ---------------- C 组：c-testsuite 两个真用例 ----------------
    for name, want in (("00149", 0), ("00150", 0)):
        src = os.path.join(ROOT, "third_party", "c-testsuite", "tests",
                           "single-exec", name + ".c")
        tp = os.path.join(rd, "cts_" + name + ".trv")
        r = run_cc(cc, src, tp)
        if r.returncode != 0:
            check("C c-testsuite %s 能编" % name, False, (r.stderr or r.stdout)[-220:])
            continue
        check("C c-testsuite %s 能编" % name, True)
        v = _trvio.run_vm(tp, max_steps=300000)
        got = getattr(v, "exit_code", None)
        check("C c-testsuite %s 实跑退出 %d" % (name, want), got == want, got)

    # ---------------- D 组：反面 / 报告 / 跨单元 ----------------
    for name, code in NEG:
        sp = os.path.join(rd, name + ".c")
        with open(sp, "w") as fp:
            fp.write(code)
        r = run_cc(cc, sp, os.path.join(rd, name + ".trv"))
        check("D %s 继续明拒（非常量成员不许静默写零）" % name,
              r.returncode != 0 and "UNSUPPORTED" in (r.stderr + r.stdout),
              (r.stderr or r.stdout)[-200:])

    g_addr, _ = report_of(cc, os.path.join(rd, "addr_cl.c"),
                          os.path.join(rd, "addr_cl_r.trv"))
    check("D 取址形态计入 gcl（=1）", g_addr == 1, g_addr)
    g_val, _ = report_of(cc, os.path.join(rd, "struct_cl.c"),
                         os.path.join(rd, "struct_cl_r.trv"))
    check("D 按值形态计入 gcl（=1）", g_val == 1, g_val)
    g_none, _ = report_of(cc, os.path.join(rd, "block_cl.c"),
                          os.path.join(rd, "block_cl_r.trv"))
    check("D 块作用域复合字面量不计入 gcl（=0）", g_none == 0, g_none)
    r = run_cc(cc, os.path.join(rd, "addr_cl.c"), os.path.join(rd, "addr_cl_q.trv"))
    check("D 默认无诊断输出（报告字段不是线索行）",
          r.returncode == 0 and "HIRV" not in (r.stderr + r.stdout),
          (r.stderr + r.stdout)[-200:])

    # TRVO 导出/导入：匿名对象的重定位跨单元仍然正确
    with open(os.path.join(rd, "lib.c"), "w") as fp:
        fp.write('struct S { int a; int b; };\n'
                 'struct S *gp = &(struct S){21,22};\n'
                 'int gf(void){ return gp->a; }\n')
    rl = run_cc(cc, os.path.join(rd, "lib.c"), os.path.join(rd, "lib.trvo"))
    check("D TRVO 导出成功（匿名对象进 GLOB 表）", rl.returncode == 0,
          (rl.stderr or rl.stdout)[-200:])
    with open(os.path.join(rd, "use.c"), "w") as fp:
        fp.write('extern int gf(void);\n'
                 'int main(void){ return gf(); }\n')
    ru = run_cc(cc, os.path.join(rd, "use.c"), os.path.join(rd, "use.trv"),
                extra=["-l", os.path.join(rd, "lib.trvo")])
    check("D TRVO 导入链接成功", ru.returncode == 0, (ru.stderr or ru.stdout)[-200:])
    if ru.returncode == 0:
        v = _trvio.run_vm(os.path.join(rd, "use.trv"), max_steps=300000)
        check("D TRVO 跨单元重定位正确（exit=21）",
              getattr(v, "exit_code", None) == 21, getattr(v, "exit_code", None))

    if "--red" not in sys.argv:
        print("GCL_LOCK OK  %d PASS / %d FAIL" % (ok, bad))
        return 0 if bad == 0 else 1

    # ---------------- E 组：红自证（每例先验「变异真生效」） ----------------
    def build_mut(tag, mutated, target):
        d2 = os.path.join(rd, "red_" + re.sub(r"\W+", "_", tag))
        shutil.rmtree(d2, ignore_errors=True)
        shutil.copytree(os.path.join(ROOT, "cc"), d2)     # unity 构建：整个 cc/ 一起复制
        if target == "cc":
            _ccsrc.write_mutation(d2, mutated, entry=CC_SRC, original=cc_text)
            sp2 = os.path.join(d2, "cc.c")
        else:
            relp = {"state": os.path.join("cg", "be_cg_state.c"),
                    "fe": os.path.join("fe_c", "fe_c.c")}[target]
            sp2 = os.path.join(d2, relp)
            with open(sp2, "w") as fp:
                fp.write(mutated)
        entry = os.path.join(d2, "cc.c")
        b2 = os.path.join(d2, "cc")
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                            + ["-I", d2, "-o", b2, entry],
                            capture_output=True, text=True, timeout=300)
        return (b2 if rb.returncode == 0 else None), rb

    def red_case(tag, mutated, target, src_name, want_bad, expect_reject=True):
        base_text = {"cc": cc_text, "state": state_text, "fe": fe_text}[target]
        check("E 变异生效：%s" % tag, mutated != base_text)
        b2, rb = build_mut(tag, mutated, target)
        if not b2:
            check("E 变异体构建：%s" % tag, False, rb.stderr[-220:])
            return
        sp = os.path.join(rd, src_name + ".c")
        tp = os.path.join(rd, "red_" + src_name + ".trv")
        r2 = run_cc(b2, sp, tp)
        out = r2.stderr + r2.stdout
        if expect_reject is True:
            check("E 红自证：%s → 旧明拒复现" % tag,
                  r2.returncode != 0 and want_bad in out, out[-220:])
            return
        if expect_reject is False and r2.returncode != 0:
            check("E 红自证：%s → 错值形态被报出" % tag, False, out[-220:])
            return
        if r2.returncode == 0:
            v = _trvio.run_vm(tp, max_steps=300000)
            got = getattr(v, "exit_code", None)
        else:
            got = None                     # 明拒也是一种「被报出」
        check("E 红自证：%s → 错值被抓出（got=%s）" % (tag, got),
              got != want_bad, out[-220:] if got is None else got)

    # 1) 不调用下降：取址形态退回旧明拒
    red_case("删掉 gcl_lower_globals 调用",
             cc_text.replace("    gcl_lower_globals();\n", "", 1),
             "cc", "addr_cl", "UNSUPPORTED")

    # 2) 删掉按值剥开：struct_cl 退回旧明拒
    red_case("删掉 init_encode 的 N_COMPOUND 分支",
             re.sub(r"    if\(init->k==N_COMPOUND\)\{.*?\n    \}\n", "", fe_text,
                    count=1, flags=re.S),
             "fe", "struct_cl", "UNSUPPORTED")

    # 3) 匿名对象不接初值：编译仍成功但值全零——旧「去掉报错就写零」的错误形态
    red_case("匿名对象丢掉初始化列表",
             state_text.replace("global_add(nm,ts?ts:\"int\",sz,n->e->e,ct)",
                                "global_add(nm,ts?ts:\"int\",sz,NULL,ct)", 1),
             "state", "addr_cl", 7, expect_reject=False)

    # 4) 重定位指向不存在的名字：静默留下 0，VM 退出码必然不等于期望
    red_case("重定位指向不存在的匿名全局",
             state_text.replace("v->s=strdup(nm);", "v->s=strdup(\"__gcl_missing\");", 1),
             "state", "addr_cl", 7, expect_reject=None)   # 明拒或静默写零，任一都算旧行为被抓出

    print("GCL_LOCK%s OK  %d PASS / %d FAIL" % (" --red" if "--red" in sys.argv else "", ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
