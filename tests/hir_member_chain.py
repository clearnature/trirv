#!/usr/bin/env python3
"""W2.2-S11 MEMBER 链三列红锁（C 前端 IR 路径）。

背景（S10.5 后五片半盘点）：MEMBER 类 56 个回退函数主卡 `hir_expr_tree#47`（点号成员的基址不是
N_VAR）与 `hir_assign_stmt_ok#5`（成员赋值基线），外加随之暴露的 union 基址与聚合体成员值：
  · `s->a.x` / `s->a.x = v` / `p->b.a.x`：点号成员基址是 N_MEMBER（含箭头链）——旧判据只收
    `N_MEMBER && !arrow` 的全点号链，箭头成员基址落到 `else if(n->l->k!=N_VAR) return 0;`；
    legacy `addr_of(N_MEMBER)` 点是 `addr_of(lv->l)` 递归、箭头是 `rwcopy(eval(ptr))+off`，HIR
    已有 `hir_lvalue_addr` 同形（但同样只收 `!arrow` 链）；`hir_dot_chain_ok` 也只收点号链与
    struct 基址。
  · union 基址：`p->u.i` / `s.u.w.lo` / `union U *p` 的 `p->i` —— `type_struct_info` 本就覆盖
    struct/union，判据处的 `==TY_STRUCT` 把 union 基址全拒。
  · 聚合体成员值作实参：`sum3(p->w)`（成员类型 struct/union）——legacy `eval_r` 对聚合体成员返回
    地址 `pa`，HIR 的字段检查只收 `hir_arr_val_ok`（字标量或数组）拒了 struct/union；lowering
    `hr_load` 会把聚合体成员当字读，须返回 H_MEMBER 地址节点（ty=成员聚合体类型，镜像 H_LOCAL 聚合）。
  · 调用结果成员：`mk(5).x` —— legacy 的 sret 调用返回 a0（缓冲地址），`addr_of(N_CALL)` 落到
    `eval(N_CALL)`；HIR 的 H_CALL 同样把调用结果留在临时寄存器，成员基址可直接 hr_lower(call)。

本片：`hir_dot_chain_ok` 泛化（箭头成员基址 / struct+union / N_CALL 返回聚合体的 quick-call 门禁）、
`hir_expr_tree`/`hir_assign_stmt_ok`/`hir_assign_val_ok` 点号成员基址放宽 + union + 聚合体成员值、
`hir_lvalue_addr`/`hr_lower` 的同形放宽（聚合体成员值返回 H_MEMBER 地址、调用结果成员基址）。
12 格形态矩阵：箭头点号读 / 箭头点号写 / 箭头点号复合赋值 / 三级箭头点号链 / union 成员点号（结构体
局部+指针）/ union 指针箭头 / 聚合体成员实参（struct→union 内 struct）/ 调用结果成员 / 两项调用结果
成员相加 / 箭头链对照 / 点号链对照；宿主 clang / 模式 0 / IR 三列退出码 + 两轨字节相同 + HIRFN 防真空。

用法：python3 tests/hir_member_chain.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

AB = "struct A { int x; };\nstruct B { struct A a; int y; };\n"
SHAPES = [
    ("arrow_dot_read",
     AB + "int f(void)\n{\n    struct B b; struct B *p = &b;\n    b.a.x = 11;\n    return p->a.x;\n}\n", 11, "f"),
    ("arrow_dot_write",
     AB + "static void set(struct B *p, int v)\n{\n    p->a.x = v;\n}\n"
          "int f(void)\n{\n    struct B b; b.a.x = 0; set(&b, 7); return b.a.x;\n}\n", 7, "f,set"),
    ("arrow_dot_compound",
     AB + "int f(void)\n{\n    struct B b; b.a.x = 5; struct B *p = &b;\n"
          "    p->a.x += 2;\n    return p->a.x;\n}\n", 7, "f"),
    ("arrow_dot_nested",
     AB + "struct C { struct B b; };\n"
          "int f(void)\n{\n    struct C c; c.b.a.x = 9; struct C *p = &c;\n"
          "    return p->b.a.x;\n}\n", 9, "f"),
    ("union_member",
     "union U { int i; char c; };\nstruct S { union U u; };\n"
     "int f(void)\n{\n    struct S s; struct S *p = &s;\n    p->u.i = 13;\n    return p->u.i;\n}\n", 13, "f"),
    ("union_ptr_arrow",
     "union U { int i; char c; };\n"
     "int f(void)\n{\n    union U u; union U *p = &u;\n    u.i = 17;\n    return p->i;\n}\n", 17, "f"),
    ("record_member_arg",
     "struct W { int lo; int hi; };\nstruct Box { struct W w; };\n"
     "static int sum3(struct W w)\n{\n    return w.lo + w.hi;\n}\n"
     "int f(void)\n{\n    struct Box b; struct Box *p = &b; b.w.lo = 3; b.w.hi = 4;\n"
     "    return sum3(p->w);\n}\n", 7, "f"),
    ("union_record_member",
     "struct W { int lo; int hi; };\nunion U { struct W w; int z; };\nstruct S { union U u; };\n"
     "static int take(struct W w)\n{\n    return w.lo * 10 + w.hi;\n}\n"
     "int f(void)\n{\n    struct S s; struct S *p = &s; s.u.w.lo = 2; s.u.w.hi = 5;\n"
     "    return take(p->u.w);\n}\n", 25, "f"),
    ("call_result_member",
     "struct S { int x; int y; };\n"
     "static struct S mk(int v)\n{\n    struct S s; s.x = v; s.y = v + 1; return s;\n}\n"
     "int f(void)\n{\n    return mk(5).x;\n}\n", 5, "f"),
    ("call_result_chain",
     "struct S { int x; int y; };\n"
     "static struct S mk(int v)\n{\n    struct S s; s.x = v; s.y = v + 1; return s;\n}\n"
     "int f(void)\n{\n    int r = mk(5).x + mk(2).y;\n    return r;\n}\n", 8, "f"),
    ("arrow_chain_control",
     "struct A { int x; }; struct B { struct A *ap; }; struct A ga;\n"
     "int f(void)\n{\n    struct B b; b.ap = &ga; b.ap->x = 4; struct B *p = &b;\n"
     "    return p->ap->x;\n}\n", 4, "f"),
    ("dot_chain_control",
     AB + "int f(void)\n{\n    struct B b; b.a.x = 6;\n    return b.a.x;\n}\n", 6, "f"),
]

MUT_ADMIT = [
    dict(tag="退回 S11：点号成员基址收回 N_MEMBER 箭头/N_CALL",
         subs=[("            if(n->l->k==N_MEMBER||n->l->k==N_CALL){ if(!hir_dot_chain_ok(n->l)) return 0; }\n",
                "            if(n->l->k==N_MEMBER&&!((Node*)n->l)->arrow){ if(!hir_dot_chain_ok(n->l)) return 0; }\n")]),
    dict(tag="退回 S11：聚合体成员值重新按字标量/数组判（拒 struct/union 字段值）",
         subs=[("(hir_arr_val_ok(sd->fields[i].type)||hirl_is_rec(sd->fields[i].type))",
                "hir_arr_val_ok(sd->fields[i].type)")]),
    dict(tag="退回 S11：调用结果成员基址 lowering 置空",
         subs=[("        } else if(!n->arrow&&n->l->k==N_CALL){\n            base=hr_lower(n->l,hc);\n",
                "        } else if(!n->arrow&&n->l->k==N_CALL){\n            base=NULL; (void)base;\n")]),
]
MUT_VALUE = [
    dict(tag="成员偏移错位 +9（H_MEMBER 的 slot 改 off+9）",
         subs=[("            m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;\n"
                "            if(type_kind(mt)==TY_ARRAY){\n",
                "            m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off+9;\n"
                "            if(type_kind(mt)==TY_ARRAY){\n")]),
]


def program(src):
    return src + "int main(void)\n{\n    return f();\n}\n"


def cell(cc, d, shape):
    tag, src, expect, fns = shape
    stem = os.path.join(d, "s_" + tag)
    csrc, hs = stem + ".c", stem + ".host"
    with open(csrc, "w") as fp:
        fp.write(program(src))
    hr = hcompile([rel(csrc), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, fn, built, blobs = {}, {}, True, {}
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(csrc), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
        blobs[mode] = open(exe, "rb").read() if os.path.exists(exe) else None
    built = built and exits[0] is not None and exits[1] is not None
    same = blobs.get(0) is not None and blobs.get(0) == blobs.get(1)
    names = [n for n in fns.split(",")]
    pinned = all(fn.get(n) == 1 for n in names)
    detail = " ".join("HIRFN %s=%r" % (n, fn.get(n)) for n in names)
    return tag, host, exits, built, same, pinned, detail, expect, names


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    n = {"A": [0, 0], "B": [0, 0]}

    def jd(name, ok, detail=""):
        emit(name, ok, detail, quiet=True)
        return bool(ok)

    with ThreadPoolExecutor(max_workers=4) as pool:
        for res in pool.map(lambda s: cell(cc, d, s), SHAPES):
            tag, host, exits, built, same, pinned, detail, expect, names = res
            oks = [jd("A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect), host == expect,
                      "宿主=%r 期望=%r" % (host, expect)),
                   jd("A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                      "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))),
                   jd("A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                      "模式 0=%r 宿主=%r" % (exits.get(0), host)),
                   jd("A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                      "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))),
                   jd("A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                      "IR=%r 宿主=%r" % (exits.get(1), host)),
                   jd("A %s 两轨最终产物逐字节相同" % tag, same, "两轨字节不同")]
            pin = jd("B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks); n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pin; n["B"][1] += 1 - pin
    print("  · %d 格（MEMBER 链 + union + 聚合体成员值 + 调用结果成员 + 对照）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_member")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_member_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S11 MEMBER 链三列锁", run_all, red))
