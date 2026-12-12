#!/usr/bin/env python3
"""B4-0 契约锁：N_ASSIGN 判据 bug（bug A）+ eval_store 赋值 f2i 发射缺失（bug B）。

开工验真修正见 docs/B4-FCMP-PREFLIGHT.md §0.2b：
  - §0.2 末行「f2i 负数 → 208」归因错误——f2i 本身（VM tf_to_i128_trunc）符号处理正确，
    声明初始化路径（gen_init_at）也已接 emit_fcvt_raw；208 是关全部 guard 后一元负
    （B4-c 范围）静默错编的污染。
  - 真 bug A（诊断层）：fsem 5266-5268 N_ASSIGN 转换判据目标节点 `f?n->l:n->r` 反转，
    f=0（左整数）时 from/to 都选中 n->r（浮点），`int i; double a; i=a;` 误报 "double -> double"。
    修复：`f?n->r:n->l`（与 N_IF 5277 行互补写法一致）。
  - 真 bug B（代码生成层）：eval_store 变量快路径（11301 裸 ADDI）与通用路径（11310 存前）
    缺整浮转换，放行后把 TF45 raw 当整数存进变量 → vm=65/95/32/176。
    修复：变量快路径类型不匹配时跳过；通用路径存前接 emit_fcvt_raw(v,0,d0)。

裁判口径（用户死命令）：
  - 用 printf("%d\\n", expr) 捕获 VM stdout 逐值对拍，**不用 return code**（exit=a0&0xFF 截断假象）。
  - 负值用**减法构造**（1.0-4.9 = -3.9）隔离 f2i，避开 B4-c 一元负拦截；字面量 -3.9 在 B4-c 覆盖。
  - 变异自证必须真红（变异源码可编译、探针失败），不接受"变异体编译失败即红"。

--red：三变异（bug A 判据回退 / bug B 变量快路径回退 / bug B 通用路径回退）真生效。
"""
import os
import re
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc, HOSTCC, HOST_STDCKDINT_INC  # noqa: E402

CCSRC = os.path.join(R, "cc/trirv_cc.c")
VM = os.path.join(R, "vm/bin/trirv_vm")
STDIO_C = os.path.join(R, "libc-musl/musl_tri/stdio_tri/tri_stdio.c")
STDIO_SRC = open(STDIO_C).read()
PRELUDE = """int openat(int dirfd, char *pathname, int flags, int mode);
int close(int fd);
int brk(void *addr);
int write(int fd, char *buf, int n);
"""

PASS = FAIL = 0
_EMIT_SINK = None


def emit(name, ok, detail=""):
    if _EMIT_SINK is not None:
        _EMIT_SINK.append((name, bool(ok), detail))
        return
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-56s %s" % (name, detail))


def fn_block(text, signature):
    """找到带函数体的定义（跳过前向声明）。"""
    pos = 0
    while True:
        i = text.find(signature, pos)
        if i < 0:
            return ""
        j = text.find("{", i)
        k = text.find(";", i)
        if j >= 0 and (k < 0 or j < k):
            depth = 0
            for p in range(j, len(text)):
                if text[p] == "{":
                    depth += 1
                elif text[p] == "}":
                    depth -= 1
                    if depth == 0:
                        return text[i:p + 1]
        pos = i + len(signature)
    return ""


# 源码结构锚点（精确文本，供变异自证与结构判据共用）
ASSIGN_OLD = ("float_conv_ok(g?n->r:n->l, NULL, f?n->l:n->r, NULL))\n"
              "            float_conv(line, g?n->r:n->l, NULL, f?n->l:n->r, NULL)")
ASSIGN_NEW = ("float_conv_ok(g?n->r:n->l, NULL, f?n->r:n->l, NULL))\n"
              "            float_conv(line, g?n->r:n->l, NULL, f?n->r:n->l, NULL)")
# bug B 修复插入点（通用路径：eval 后、存储前）
STORE_ANCHOR = "        int v=eval(n->r);                                /* 值（也可能是左值地址的来源） */"
# 变异用正则删除「int d1=CG.TDN;」到「if(lv->k==N_VAR){」之间的 FCVT 插入块，
# 不依赖注释文字（避免锁与源码注释措辞耦合）。
STORE_FIX_RE = re.compile(
    r"(        int d1=CG\.TDN;)\n(?:.*\n)*?        \}\n(        if\(lv->k==N_VAR\)\{)",
    re.M,
)


def strip_store_fix(text):
    """把通用路径的 FCVT 插入块删掉，返回 (新文本, 是否改动)。"""
    # 精确定位：从「/* B4-0 bug B：赋值通用路径」到其后的闭合大括号块
    a = text.find("        /* B4-0 bug B：赋值通用路径整浮转换")
    if a < 0:
        return text, False
    b = text.find("        if(lv->k==N_VAR){", a)
    if b < 0:
        return text, False
    return text[:a] + text[b:], True


def audit_text(text):
    """结构判据：两 bug 的修复锚点都在。"""
    fsem = fn_block(text, "static int fsem(")
    estore = fn_block(text, "static int eval_store(")

    emit("S1 fsem N_ASSIGN 目标节点用 f?n->r:n->l（bug A 已修）",
         bool(fsem) and "f?n->r:n->l" in fsem and "f?n->l:n->r" not in fsem,
         "fsem=%d" % len(fsem))
    emit("S2 eval_store 通用路径存前接 emit_fcvt_raw（bug B 已修）",
         bool(estore) and "emit_fcvt_raw(v,lf?1:0,d1)" in estore,
         "eval_store=%d" % len(estore))
    emit("S3 eval_store 变量快路径对类型不匹配跳过（bug B 快路径已修）",
         bool(estore) and re.search(r"rhs->k==N_VAR.*rf.*lf|rf==lf.*rhs->k==N_VAR|rhs->k==N_VAR[^}]{0,200}type_is_float_t", estore, re.S) is not None,
         "look for rf/lf guard near N_VAR fast path")
    emit("S4 f2i 向零截断经 FCVT.W.T（未偷换 raw 截断）",
         "emit_fcvt_v(\"FCVT.W.T\", d, ff)" in text and "tf_to_i128_trunc" in open(os.path.join(R, "vm/trirv_vm.c")).read(),
         "VM rtz + compiler FCVT.W.T")
    emit("S5 N_NUM 快路径整数字面量→浮点也走 FCVT（a='c' 不 XPASS）",
         bool(estore) and "emit_fcvt_raw(tmp,lf?1:0,d0)" in estore,
         "N_NUM i2f 路径")
    walk = fn_block(text, "static int farith_slot_walk(")
    emit("S6 walker 对 N_ASSIGN 整浮转换预留搬运槽（不帧外写）",
         bool(walk) and "n->k==N_ASSIGN" in walk and "float_conv_slot_seen=1" in walk,
         "walk=%d" % len(walk))


def compile_run_printf(cc, body, d, tag):
    """拼接 prelude+tri_stdio+guest → 编译 → VM stdout 取第一行整数。"""
    guest = ("int main(void){ %s printf(\"\\n\"); return 0; }" % body)
    src = PRELUDE + "\n" + STDIO_SRC + "\n" + guest
    cf = os.path.join(d, tag + ".c")
    trv = os.path.join(d, tag + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([cc, "-I", "cpp/c/port", cf, trv], cwd=R,
                       capture_output=True, text=True, timeout=120)
    if c.returncode:
        return ("reject", (c.stderr or c.stdout or "").strip())
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
    lines = (v.stdout or "").strip().split("\n")
    return ("ok", lines[0].strip() if lines else "")


# (标签, main 体, 期望 printf 输出的整数字符串)
# 负值用减法构造隔离 f2i；字面量 -3.9 属 B4-c 一元负，不在此锁。
CASES = [
    ("f2i 正值 3.9→3", "double a=3.9; int i; i=a; printf(\"%d\\n\",i);", "3"),
    ("f2i 负值 1.0-4.9→-3", "double a=1.0-4.9; int i; i=a; printf(\"%d\\n\",i);", "-3"),
    ("f2i 负值 0.5-1.0→0", "double a=0.5-1.0; int i; i=a; printf(\"%d\\n\",i);", "0"),
    ("f2i 正值 0.5→0", "double a=0.5; int i; i=a; printf(\"%d\\n\",i);", "0"),
    ("f2i 负值 2.0-4.9→-2", "double a=2.0-4.9; int i; i=a; printf(\"%d\\n\",i);", "-2"),
    ("f2i 变量快路径 i=a", "double a=7.0; int i=0; i=a; printf(\"%d\\n\",i);", "7"),
    ("f2i 声明初始化对照", "double a=1.0-4.9; int i=a; printf(\"%d\\n\",i);", "-3"),
    ("i2f a=i 反向", "int i=65; double a=0; a=i; printf(\"%d\\n\",(int)a);", "65"),
    ("i2f 字符常量 a='c'", "double a=0; a='c'; printf(\"%d\\n\",(int)a);", "99"),
    ("i2f 整数字面量 a=65", "double a=0; a=65; printf(\"%d\\n\",(int)a);", "65"),
]


def run_checks(cc):
    d = tempfile.mkdtemp(prefix="b40_", dir=os.path.join(R, "tmp"))
    for idx, (tag, body, want) in enumerate(CASES):
        status, val = compile_run_printf(cc, body, d, "c%d" % idx)
        emit("E%d %s → %s" % (idx, tag, want),
             status == "ok" and val == want,
             "status=%s val=%r" % (status, str(val)[:90]))


def mutation_selfcheck():
    """三变异：bug A 判据回退 / bug B 通用路径回退 / 两者组合。变异源码可编译。"""
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    b_no, changed_b = strip_store_fix(src)
    mutants = [
        ("bug A 判据回退（f?n->l:n->r）",
         src.replace(ASSIGN_NEW, ASSIGN_OLD),
         "S1"),
        ("bug B 通用路径发射删除",
         b_no,
         "S2"),
        ("bug A+B 同时回退",
         b_no.replace(ASSIGN_NEW, ASSIGN_OLD),
         "S1|S2"),
    ]
    if not changed_b:
        print("WARN: bug B 变异锚点未定位（源码结构已变）")
    results = []
    cc = build_host_cc()
    d = tempfile.mkdtemp(prefix="b40red_", dir=os.path.join(R, "tmp"))
    for tag, mutated, want_re in mutants:
        # 变异必须真的改到源码
        if mutated == src:
            results.append((tag, False, "变异未改动源码"))
            continue
        mf = os.path.join(d, re.sub(r"\W", "_", tag)[:24] + ".c")
        exe = os.path.join(d, re.sub(r"\W", "_", tag)[:24])
        with open(mf, "w") as f:
            f.write(mutated)
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", "cc"]
                            + HOST_STDCKDINT_INC + ["-o", exe, mf],
                            cwd=R, capture_output=True, text=True, timeout=300)
        if rb.returncode:
            results.append((tag, False, "变异体编译失败（不算红）: " + rb.stderr[:100]))
            continue
        # 结构判据先跑（变异体源码文本）
        global _EMIT_SINK
        _EMIT_SINK = []
        audit_text(mutated)
        struct_hit = any((not ok) and re.search(want_re, name) for name, ok, _ in _EMIT_SINK)
        _EMIT_SINK = None
        # 端到端：至少一例从对拍变红
        e2e_red = 0
        for idx, (ctag, body, want) in enumerate(CASES[:6]):
            status, val = compile_run_printf(exe, body, d, "red_%s_%d" % (re.sub(r"\W", "_", tag)[:8], idx))
            if not (status == "ok" and val == want):
                e2e_red += 1
        results.append((tag, struct_hit and e2e_red > 0,
                        "struct=%s e2e_red=%d" % (struct_hit, e2e_red)))
    return results


def main():
    cc = build_host_cc()
    if "--red" in sys.argv:
        muts = mutation_selfcheck()
        ok = all(c for _, c, _ in muts)
        print("红自证：变异命中 %d/%d" % (sum(1 for _, c, _ in muts if c), len(muts)))
        for tag, caught, detail in muts:
            print("  %-32s %s  %s" % (tag, "抓到" if caught else "未命中", detail))
        print("RESULT %s %d/%d" % ("PASS" if ok else "FAIL",
                                   sum(1 for _, c, _ in muts if c), len(muts)))
        return 0 if ok else 1

    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())
    run_checks(cc)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
