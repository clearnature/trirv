#!/usr/bin/env python3
"""X1 生产者手搓节点扫描（X1 字节恒等契约纪律 · 机制 ③，2026-12-20 用户裁决）。

背景（DEF-X1-AGG-INIT-MCALL-01）：`V r = <调用>;` 的初始化分支手搓 CALL 节点（被调名 + 显式实参），
没走 ir_call——成员调用丢接收者实参、虚调用丢虚分派，且不过门禁，静默错编（exit 0）。
纪律：用户源程序里的调用 / 成员访问 / 转换 / 聚合拷贝，只许经唯一入口构造
（ir_call / ir_member / ir_wrap_narrow / ir_expr 的 INCDEC 分支 …）；手搓节点只许用于「编译器
自拼」的形状（ctor / dtor / 分配 / __dc_N helper / ctor 赋槽 / helper 函数体），且每处都要有
镜像审核记录（对照降级 C 的哪个文本形态、为什么不涉及接收者 / 虚分派）。

扫什么（cpp/c/cpp_ir_*.c）：
  ① 直接节点构造 ir_node(f, "OP", …)——OP ∈ SHAPE_OPS（值形态节点），不在其规范构造器里的；
  ② ir_call_node / ir_call_node_ind 的调用点（谁在拼 CALL），不在 ir_call 里的。
判定：每个手搓点（文件 · 函数 · 节点种类）必须在 AUDIT 表里有记录；没有 → 退出码 1
（新增手搓构造必须先登记镜像审核）。规范构造器自身不算手搓。

用法：python3 tools/prod_handwritten_scan.py [--markdown]
退出码：0 = 全部手搓点有审核记录；1 = 有未审核的手搓点；2 = 没跑成
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# 值形态节点：用户程序语义（调用 / 成员 / 转换 / 自增自减 / 聚合拷贝 / 装载 / 取地址）
SHAPE_OPS = ("CALL", "MEMBER", "CONV", "INCDEC", "COPY", "LOAD", "FRAME")

# 规范构造器：在这些函数体内构造对应节点 = 唯一入口，不算手搓
CANONICAL = {
    "ir_call_node": ("CALL",),
    "ir_call_node_ind": ("CALL",),
    "ir_member": ("MEMBER",),
    "ir_member_raw": ("MEMBER",),
    "ir_value": ("LOAD",),
    "ir_addr": ("FRAME",),
    "ir_this_member": ("MEMBER",),
}

# 镜像审核记录：(文件名, 函数名, 节点种类) → (镜像的降级 C 形态, 为什么不涉及接收者 / 虚分派)
# 登记规则：新增手搓点先在这里写清「对照降级 C 的哪段文本」，再改码；审核结论随 T2-b/T2-c 复核。
AUDIT = {
    # ---- cpp_ir_stmt.c：编译器自拼的调用（被调名固定，不来自用户表达式）----
    ("cpp_ir_stmt.c", "ir_dtor_call", "CALL"):
        ("`X_dtor(&obj)` / `X_dtor(ptr)`（l_emit_dtors 的作用域析构调用）",
         "析构在声明子集内非虚（虚析构 parser 拒），被调名由类键定，无接收者分派"),
    ("cpp_ir_stmt.c", "ir_alloc_call", "CALL"):
        ("`__tri_new(sizeof(struct X))` / `X_new(sizeof(struct X))`（l_alloc_expr）",
         "分配函数是自由函数，唯一实参 = 尺寸常量"),
    ("cpp_ir_stmt.c", "ir_ctor_after_new", "CALL"):
        ("`X_ctor(p, 实参…)`（new 表达式的构造调用）",
         "ctor 非虚；接收者 = new 的结果值；实参经 ir_expr"),
    ("cpp_ir_stmt.c", "ir_hoist_one", "CALL"):
        ("`X_ctor(&tn, 实参…)`（带参构造的类类型临时量物化）",
         "ctor 非虚；接收者 = 临时量 FRAME；实参经 ir_val"),
    ("cpp_ir_stmt.c", "ir_hoist_one", "COPY"):
        ("`struct X tn; tn = <调用>;`（hoist_pre 通道 2 的赋值形）",
         "COPY 的源节点来自 ir_expr(ce) → ir_call（接收者 / 虚分派在 ir_call 里），这里只拼两步形态"),
    ("cpp_ir_stmt.c", "ir_stmt1", "CALL"):
        ("`X_ctor(&name, 实参…)` / `X_dtor(&name)`（直接初始化、作用域析构、return 析构）",
         "ctor / dtor 非虚，被调名由类键定；实参经 ir_val / ir_expr"),
    ("cpp_ir_stmt.c", "ir_stmt1", "COPY"):
        ("`struct X name; name = <调用>;`（NK_COPYINIT 的 init-from-sret-call 两步形）与隐式拷贝 `struct X q; q = rhs;`",
         "DEF-X1-AGG-INIT-MCALL-01 修复后：源节点来自 ir_expr(s->a) → ir_call（唯一调用入口），"
         "且先过 ir_gate_call；这里只拼 COPY(FRAME, CALL/FRAME)"),
    ("cpp_ir_stmt.c", "ir_expr_stmt", "COPY"):
        ("语句位聚合体赋值 `*(p) = tmp` / `q = p` / `V b = a`（NK_ASSIGN 的聚合体分支）",
         "左值地址来自 ir_expr/ir_addr（解引用目标包 BIN -2 rwcopy 镜像 C 前端 addr_of），"
         "右值为局部聚合体帧地址；不涉及接收者或虚分派"),
    ("cpp_ir_stmt.c", "ir_dtor_call", "FRAME"):
        ("`X_dtor(&name)` 的对象地址", "作用域析构的对象 = 本函数的局部槽，地址由槽号定"),
    ("cpp_ir_stmt.c", "ir_hoist_one", "FRAME"):
        ("`struct X tn;` 的临时量地址（COPY 的目标 / 构造调用的 this）",
         "提升出的临时量是本函数的局部槽，地址由槽号定；没有非局部变量的地址求值"),
    ("cpp_ir_stmt.c", "ir_stmt1", "FRAME"):
        ("直接初始化 / 拷贝初始化的 `&name`（构造调用的 this、COPY 的目标）",
         "被初始化对象是本函数的局部槽，地址由槽号定"),
    ("cpp_ir_stmt.c", "ir_emit_ctors", "CALL"):
        ("`Base_ctor((Base *)this_, 实参…)`（规范化初始化清单的位 0 基类构造链）",
         "ctor 非虚；接收者 = this 上转后的地址"),
    # ---- cpp_ir_expr.c ----
    ("cpp_ir_expr.c", "ir_wrap_narrow", "CONV"):
        ("char / bool 操作数对齐（R5）：`CONV EXT int`", "无接收者；只换类型宽度"),
    ("cpp_ir_expr.c", "ir_expr", "CONV"):
        ("显式强转 `(T)x`（NK_NAMEDCAST，hir_conv_classify 同判据）", "一元转换，无调用"),
    ("cpp_ir_expr.c", "ir_expr", "INCDEC"):
        ("`++x` / `x++` 的 H_INCDEC 值节点（RFC-M4-03）", "规范构造器（值位置自增自减只此一处）"),
    ("cpp_ir_expr.c", "ir_recv", "CONV"):
        ("基类方法的隐式接收者 `(Base *)this_`（l_this_recv 的显式 cast）",
         "CONV NONE 直通，不产生指令；只用于 this 上转"),
    # X1-T2-b-1（2026-12-20）：STRUCT 行改嵌套镜像后，两类基址要显式转到字段所在的类视图
    ("cpp_ir_expr.c", "ir_member_base", "CONV"):
        ("继承成员访问的基址 `((struct A *)this_)->a`（l_member_base_path 全零路径的 cast 形；声明类 ≠ 基址静态类时才发）",
         "CONV NONE 直通，不产生指令；全零路径零调整，只为让 MEMBER 的基指针类型对上装载器 hirl_member_ok"),
    ("cpp_ir_expr.c", "ir_root_base", "CONV"):
        ("虚根头字段访问的基址 `((struct R *)this_)->__vtbl` / `((struct R *)源)->__vtbl`（l_ctor_vset / dynamic_cast / typeid）",
         "CONV NONE 直通，不产生指令；__vtbl / __owner 只声明在虚根类 STRUCT 行，基址静态类 ≠ 虚根时才发"),
    ("cpp_ir_stmt.c", "ir_emit_ctors", "CONV"):
        ("`Base_ctor((Base *)this_, …)` 的 cast 实参", "CONV NONE 包裹，镜像 C 文本 cast-arg 的慢路径 staging 序"),
    ("cpp_ir_stmt.c", "ir_emit_dtor_fn", "CALL"):
        ("`X_dtor_body(this_); Base_dtor((struct Base *)this_);`（l_emit_dtor 的分离形态：用户体单独成函数，"
         "之后逆序析构子对象）",
         "DEF-X1-BASE-DTOR-01：析构在声明子集内非虚，被调名由类键定；两个实参都是 this，无接收者分派"),
    ("cpp_ir_expr.c", "ir_dyncast", "CALL"):
        ("`((struct T *)__dc_N(src, ((struct R *)src)->__vtbl->__ti))`",
         "被调名 = TU 级 helper 符号（固定），两个实参 = 源指针值与动态 ti；不涉及成员分派"),
    # X1-T2-b-2a（2026-12-20）：带虚多基——附加虚表 / thunk / __dc_N owner 形 / 调用结果作 MEMBER 基址
    ("cpp_ir_expr.c", "ir_typed_base", "CONV"):
        ("子对象路径的基址不是「指向源类的指针」时补强转：`((struct D *)__dc_1(…))->__base1`"
         "（dynamic_cast 调用结果的节点类型是 ptr(void)）",
         "CONV NONE 直通，不产生指令；类型已相符的基址原样返回，只为让 MEMBER 的基指针类型对上装载器 hirl_member_ok"),
    ("cpp_ir_stmt.c", "ir_xvt_store", "CONV"):
        ("ctor 附加表块的接收者 `((struct R *)&this_->__base<i>)->__vtbl` / `->__owner`（l_ctor_vset 附加表循环）",
         "CONV NONE 直通，不产生指令；降级文本每行各写一遍接收者，这里每次调用各发一份 MEMBER 链 + CONV"),
    ("cpp_ir_stmt.c", "ir_dc_owner", "CONV"):
        ("`__dc_N` 的 owner 形返回值 `((struct T *)((struct SrcRoot *)obj)->__owner)`（dc_result，目标 = 完整对象）",
         "两处强转都是 CONV NONE 直通；LOAD(__owner) 经规范构造器 ir_member_raw + ir_value；目标不在偏移 0 的形态仍拒收（T2-b-2b）"),
    ("cpp_ir_stmt.c", "ir_emit_thunks", "CALL"):
        ("附加虚表的 thunk 体 `R X_th<seq>_<slot>(struct R *this_, 形参…) { return impl(this_->__owner, 形参…); }`（l_emit_thunks）",
         "编译器自拼的调用：被调 = 该槽的最终实现者（按类键定、直接调用，不分派）；首实参 = LOAD(this_->__owner)，其余 = 形参本体"),
}


def enclosing_fn(lines, idx):
    """向上找最近的函数定义头（列 0 起、含 ( 、不以 ; 结尾），取 ( 前的标识符。"""
    for j in range(idx, -1, -1):
        l = lines[j]
        if not l or l[0] in " \t#/*":
            continue
        m = re.match(r"^(?:static\s+)?[A-Za-z_][\w \*]*?\b([A-Za-z_]\w*)\s*\(", l)
        if m and not l.rstrip().endswith(";"):
            return m.group(1)
    return "?"


def scan():
    """返回手搓点列表：dict(file, fn, op, line, via)。"""
    pts = []
    for path in sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "cpp_ir_*.c"))):
        base = os.path.basename(path)
        lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
        for i, l in enumerate(lines):
            fn = enclosing_fn(lines, i)
            if fn == "ir_node":
                continue
            for m in re.finditer(r'ir_node\(&?\w+,\s*"([A-Z_]+)"', l):
                op = m.group(1)
                if op not in SHAPE_OPS:
                    continue
                if op in CANONICAL.get(fn, ()):
                    continue                      # 规范构造器自身
                pts.append(dict(file=base, fn=fn, op=op, line=i + 1, via="ir_node"))
            if fn != "ir_call" and fn not in ("ir_call_node", "ir_call_node_ind"):
                m = re.search(r"\bir_call_node(_ind)?\(", l)
                if m:
                    pts.append(dict(file=base, fn=fn, op="CALL", line=i + 1,
                                    via="ir_call_node" + (m.group(1) or "")))
    return pts


def main():
    pts = scan()
    keys = sorted(set((p["file"], p["fn"], p["op"]) for p in pts))
    missing = [k for k in keys if k not in AUDIT]
    stale = [k for k in AUDIT if k not in keys]
    if "--markdown" in sys.argv:
        print("| 文件 · 函数 · 节点 | 行 | 镜像的降级 C 形态 | 为什么不涉及接收者 / 虚分派 |")
        print("|---|---|---|---|")
        for k in keys:
            where = ", ".join(str(p["line"]) for p in pts if (p["file"], p["fn"], p["op"]) == k)
            a = AUDIT.get(k, ("**未审核**", ""))
            print("| `%s` · `%s` · %s | %s | %s | %s |" % (k[0], k[1], k[2], where, a[0], a[1]))
        return 1 if missing else 0
    print("X1 生产者手搓节点扫描：%d 处（%d 个 文件·函数·节点 键）" % (len(pts), len(keys)))
    for k in keys:
        where = ", ".join(str(p["line"]) for p in pts if (p["file"], p["fn"], p["op"]) == k)
        mark = "审核 " if k in AUDIT else "未审核"
        print("  [%s] %s:%s():%s  行 %s" % (mark, k[0], k[1], k[2], where))
    if stale:
        print("审核表里的陈旧条目（源码里已无此手搓点，删记录）：")
        for k in stale:
            print("  " + " : ".join(k))
    if missing:
        print("未审核的手搓点（新增手搓构造必须先在 AUDIT 里登记镜像审核，再改码）：")
        for k in missing:
            print("  " + " : ".join(k))
        return 1
    if stale:
        return 1
    print("全部手搓点有审核记录。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
