/* cpp_ir_emit.c —— X1 的 C++ 前端 → Typed-HIR 模块文本生产者：模块级与入口（M4 领地，RFC-M4-02）。
 *
 * 只在 TRV_CPP_IR=1 时由 tricpp.c 调（缺省 0 仍走 C 文本路径 lower_tu_run）。
 * 把 TU 直接写成 HIR 1 模块文本（消费者 trirv_cc --hir，契约见 cc/hir.h），不再经降级 C
 * 的解析。模块级顺序与 lower_tu_run 的输出序一致：类序（l_class_order）的 STRUCT →
 * 每类 _ti/_tiid → 用户全局 → 各类方法 → 各类 ctor/dtor → 自由函数 → main。
 * 两轨的最终 .trv 必须逐字节相同（tests/cpp_ir_dual.py）。
 * 本批（T0b-1）只收 T0 面：无基类/虚表/模板/异常/析构/字符串字面量/循环/switch/三目/new；
 * 越界形态 ir_fail（非零退出、不写任何产物），不静默回退（G-NOT-VACUOUS）。
 * 自举子集：纯 ISO C，无 VLA、无二元位运算。 */
#include "cpp_ir.h"
#include "cpp_mangle.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int IR_FNS = 0; /* 已写出的函数数（ir_fn_close 累加） */
int IR_NODES = 0; /* 已写出的 HIR 节点数 */

/* 越界形态的毒化标志。ir_fail 只记下第一条原因并置位；此后 ir_* 的入口见标志即返回 -1、
 * 不再建节点（各处 ir_fail 之后紧跟 return，不带毒继续走会读到越界的槽/实参表）；
 * 函数驱动在收尾处检查并停下，入口不写任何产物。
 * 不用 setjmp/longjmp：0.1.17 起退役，port 与 guest libc 都没有 setjmp.h，自举会断。 */
int IR_FAILED = 0;
static const char *IR_FAIL_WHY;
static char **IR_LINES;
static int IR_NLINE, IR_CAPLINE;

void ir_fail(const char *what) {
    if (!IR_FAILED) {
        IR_FAIL_WHY = what;
    }
    IR_FAILED = 1;
}

static int ir_fail_exit(void) {
    fprintf(stderr, "tricpp: TRV_CPP_IR=1：形状不在本批直出范围（%s）；未写任何产物\n",
        IR_FAIL_WHY ? IR_FAIL_WHY : "?");
    return 1;
}

void ir_bug(const char *what) {
    l_bug(what);
}

/* 同 lo_printf：量长、写两趟各起一次 va_start。不用 va_copy——guest libc 没有它，
 * 前端在 VM 上自举会断在链接（selfhost_build；2026-12-18 X1-T0b-1 终轮门禁实测）。 */
void ir_emit_line(const char *fmt, ...) {
    va_list ap;
    int need;
    char *buf;

    va_start(ap, fmt);
    need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) {
        ir_bug("vsnprintf");
    }
    buf = lo_alloc((size_t)need + 1);
    va_start(ap, fmt);
    vsnprintf(buf, (size_t)need + 1, fmt, ap);
    va_end(ap);
    if (IR_NLINE >= IR_CAPLINE) {
        IR_CAPLINE = IR_CAPLINE ? IR_CAPLINE * 2 : 256;
        IR_LINES = realloc(IR_LINES, sizeof(char *) * (size_t)IR_CAPLINE);
        if (!IR_LINES) {
            ir_bug("模块文本内存");
        }
    }
    IR_LINES[IR_NLINE++] = buf;
}

const char *ir_type_tok(CType *ty) {
    int k;

    if (!ty) {
        return "void";
    }
    if (ctype_is_ref(ty) || type_kind(ty) == TY_PTR) {
        return lo_printf("ptr(%s)", ir_type_tok(ctype_pointee(ty)));
    }
    k = type_kind(ty);
    if (k == TY_STRUCT) {
        return lo_printf("struct(%s)", l_flat(ctype_name(ty)));
    }
    if (k == TY_INT) {
        return "int";
    }
    if (k == TY_CHAR) {
        return "char";
    }
    if (k == TY_BOOL) {
        return "bool";
    }
    if (k == TY_VOID) {
        return "void";
    }
    ir_fail("该类型不在 T0 面");
    return "-";
}

static ClassInfo *ir_class(const char *ckey) {
    ClassInfo *ci = ckey ? sema_find_class(GS, ckey) : NULL;
    if (!ci) {
        ir_bug("类未登记");
    }
    /* X1-T2-a（2026-12-19）：虚表类放行（单继承位 0）——X_v/X_vt/X_ti 模块面 +
     * 类 STRUCT 行首 __vtbl/__owner + ctor 赋槽 + 虚分派，与降级 C
     * （cpp_lower_vtbl.c 的 l_emit_vtbls/l_ctor_vset）逐序镜像。
     * X1-T2-b-2a：带虚的多基放行——附加虚表 X_vt<seq>、thunk、ctor 附加表块、
     * __dc_N owner 形同批镜像（带虚多基此前拒「多基继承（本批只收单基位 0）」）。 */
    /* 虚根（非多态基类下由派生类新增虚函数）不在本批：降级 C 也没给它布局 __vtbl
     * （`struct B { struct A __base; };`，模式 0 运行期读到的是垃圾），直出照发只会得到
     * 装载器拒收的模块（ctor 赋槽节点从 ROOT 不可达）。在源头拒，T2-b 连同模式 0 一起修。
     * X1-T2-b-2a（判据收紧到真正的缺口）：位 0 基链根不多态时，类的槽只要**全部**落在
     * 附加表里（位 i>0 的多态基，各子对象自带虚根头）就可达——`class A {}; class VB { virtual
     * int fb(); }; class D : public A, public VB` 的 D 没有「不可达的槽」，与降级 C 一致；
     * 有任何一个槽不在附加表里才是虚根。 */
    if (ci->nvslots > 0 && ci->nbases > 0) {
        const char *r = l_root_of(GS, ci->bases[0]);
        ClassInfo *ri = r ? sema_find_class(GS, r) : NULL;

        if (!ri || ri->nvslots == 0) {
            ExtraVt vts[S_MAX_MEMBERS];
            int nvt = l_extra_vts(GS, ci, vts, S_MAX_MEMBERS);

            for (int s = 0; s < ci->nvslots; s++) {
                int cov = 0;
                for (int v = 0; v < nvt && !cov; v++) {
                    ClassInfo *vi = sema_find_class(GS, vts[v].root);
                    for (int j = 0; vi && j < vi->nvslots; j++) {
                        if (!strcmp(vi->vslots[j], ci->vslots[s])) {
                            cov = 1;
                            break;
                        }
                    }
                }
                if (!cov) {
                    ir_fail("虚根（非多态基类下新增虚函数）");
                }
            }
        }
    }
    /* X1-T2-b-2a 边界：基子树里的嵌套虚根（附加表挂点路径 ≥2 跳，E : D、D : VA, VB 的
     * `E_vt2`）——模式 0 的附加表接收者还是混合链文本 `&this_->__base.__base1`，C 前端
     * HIR 路径对它回退（结构前提不成立）。T2-b-2b 换单箭头形态后放行。
     * E 自己可以是单基（只看挂点路径深度）。 */
    if (ci->nvslots > 0) {
        ExtraVt vts[S_MAX_MEMBERS];
        int nvt = l_extra_vts(GS, ci, vts, S_MAX_MEMBERS);

        for (int v = 0; v < nvt; v++) {
            if (vts[v].n >= 2) {
                ir_fail("嵌套附加虚表（T2-b-2b）");
            }
        }
    }
    return ci;
}

static int ir_al9(int x) {
    return (x + 8) / 9 * 9;
}

static int ir_struct_size(ClassInfo *ci);

/* 基类（按类键）作 `struct X __base<i>` 成员的占位：完整尺寸；零尺寸（空类）成员按 9 计
 * （cc/type.c layout_struct：`sz = ft->size ? ft->size : 9`）。
 * DEF-X1-EMPTYBASE-LAYOUT-01（2026-12-20 机制② 核出）：空类（零字段的非多态类）
 * 自身 sizeof = 0，但作为成员 `struct A __base;` 仍占 9 tryte；此前平铺把它抹成零字段，
 * 派生类成员落在偏移 0、对象尺寸少 9——降级 C 轨 b 在偏移 9。与 STRUCT 行的
 * `__base:struct(A):0` 占位字段同账。
 * X1-T2-b-1：从「位 0 一个基」泛化到逐基（多基）；空基的占位随嵌套传递
 * （`class A{}; class B:A{int b;}; class C:B{int c;}` 的 C 结构体 = 9 + 9 + 9 = 27）。 */
static int ir_key_span(const char *bkey) {
    int sz = ir_struct_size(ir_class(bkey));
    return sz > 0 ? sz : 9;
}

/* 类 ci 的 C 结构体里「自身成员的起点」：虚根头（18）+ 全部基子对象占位。 */
static int ir_own_start(ClassInfo *ci) {
    int off = (ci->nvslots > 0 && !ci->base) ? 18 : 0;

    for (int i = 0; i < ci->nbases; i++) {
        off += ir_key_span(ci->bases[i]);
    }
    return off;
}

/* 基 i 子对象在类 ci 的 C 结构体里的偏移：虚根头（18）+ 前序基完整尺寸累计
 * （`struct D { struct A __base; struct B __base1; … }`）。 */
int ir_base_off(ClassInfo *ci, int i) {
    int off = (ci->nvslots > 0 && !ci->base) ? 18 : 0;

    for (int j = 0; j < i; j++) {
        off += ir_key_span(ci->bases[j]);
    }
    return off;
}

/* 类在降级 C 里 `struct X` 的 sizeof：cc/type.c layout_struct 施加在降级 C 结构体上的结果，
 * 逐条镜像——每个成员（含基子对象成员）放到 9 的倍数、按自身尺寸推进（零尺寸按 9）、
 * 有字段时至少 9、末尾取整到 9。此前 = sema_class_size（每成员一槽的近似值）+ 直接空基
 * 各 9：嵌套空基（B:A 空基 → C:B）漏计、char 成员后的成员偏移不同。
 * 与 ir_struct_fields / ir_member_offset 同一套规则（三处共用 ir_own_start / ir_key_span）。 */
static int ir_struct_size(ClassInfo *ci) {
    int off = ir_own_start(ci);

    for (int i = 0; i < ci->nmems; i++) {
        off = ir_al9(off);
        off += ir_type_size(ci->mems[i].ty);
    }
    if (off < 9 && (ci->nmems > 0 || ci->nbases > 0 || (ci->nvslots > 0 && !ci->base))) {
        off = 9;
    }
    return ir_al9(off);
}

int ir_c_size(ClassInfo *ci) {
    return ir_struct_size(ci);
}

int ir_type_size(CType *ty) {
    if (ctype_is_ref(ty) || type_kind(ty) == TY_PTR) {
        return 9;
    }
    switch (type_kind(ty)) {
    case TY_INT: return 9;
    case TY_CHAR: return 1;
    case TY_BOOL: return 1;
    case TY_STRUCT: return ir_c_size(ir_class(ctype_name(ty)));
    default: ir_fail("该类型的尺寸不在 T0 面");
    }
    return 0;
}

int ir_type_align(CType *ty) {
    int k = type_kind(ty);
    return (k == TY_CHAR || k == TY_BOOL) ? 1 : 9;
}

CType *ir_member_type(const char *ckey, const char *mem) {
    ClassInfo *ci = ir_class(ckey);
    for (int i = 0; i < ci->nmems; i++) {
        if (!strcmp(ci->mems[i].name, mem)) {
            return ci->mems[i].ty;
        }
    }
    return NULL;
}

/* 类自己或任一基子树里声明了成员 mem（sema 已拒二义，命中唯一）。 */
static int ir_class_has(const char *ckey, const char *mem) {
    ClassInfo *ci = ir_class(ckey);
    for (int i = 0; i < ci->nmems; i++) {
        if (!strcmp(ci->mems[i].name, mem)) {
            return 1;
        }
    }
    for (int i = 0; i < ci->nbases; i++) {
        if (ir_class_has(ci->bases[i], mem)) {
            return 1;
        }
    }
    return 0;
}

/* 成员在 C 结构体布局里的偏移：降级 C 的声明序，每个成员放到 9 的倍数（layout_struct）。
 * X1-T1：单继承链——基类子对象在前（C 文本 `struct D { struct B __base; … }`），
 * 自身成员偏移先累计基类完整尺寸；成员不在自身（继承成员）时递归基类查询。
 * X1-T2-b-1：多基——基类按声明序逐个在前（`__base` / `__base<i>`），继承成员递归到
 * 声明它的那个基子树，偏移 = 该基子对象偏移 + 基类系偏移。 */
int ir_member_offset(const char *ckey, const char *mem) {
    ClassInfo *ci = ir_class(ckey);
    int off = ir_own_start(ci); /* 虚根类含 X1-T2-a 的 18 头，与降级 C、sema class_size_r 同账 */

    for (int i = 0; i < ci->nmems; i++) {
        off = ir_al9(off);
        if (!strcmp(ci->mems[i].name, mem)) {
            return off;
        }
        off += ir_type_size(ci->mems[i].ty);
    }
    for (int i = 0; i < ci->nbases; i++) {
        if (ir_class_has(ci->bases[i], mem)) {
            return ir_base_off(ci, i) + ir_member_offset(ci->bases[i], mem);
        }
    }
    ir_bug("成员不在类里");
    return 0;
}

/* 45-trit 字 → 9 个 5-trit 组、每组一字节（TRV2 数据段的字内布局）；负数按平衡三进制逐组取余。 */
static char *ir_word_hex(long long v) {
    char *out = lo_alloc(19);
    for (int i = 0; i < 9; i++) {
        long long r = v % 243;
        if (r < 0) {
            r += 243;
        }
        snprintf(out + i * 2, 3, "%02llx", (unsigned long long)r);
        v = (v - r) / 243;
    }
    out[18] = 0;
    return out;
}

/* 字节串 → 十六进制；extra = 追加的 NUL 个数 */
static char *ir_bytes_hex(const char *s, int extra) {
    size_t n = strlen(s);
    char *out = lo_alloc(n * 2 + (size_t)extra * 2 + 1);
    for (size_t i = 0; i < n + (size_t)extra; i++) {
        snprintf(out + i * 2, 3, "%02x", i < n ? (unsigned)(unsigned char)s[i] : 0u);
    }
    return out;
}

static const char *ir_ckey(Node *cd) {
    return cd->s2 ? cd->s2 : cd->s;
}

/* X1-T2-b-1：STRUCT 行 = 降级 C 结构体的逐字段镜像——虚根头两字段（X1-T2-a）、每个基一条
 * `__base` / `__base<i>:struct(<基类>):<偏移>`（嵌套子对象，与 C 文本同名同序）、自身成员
 * （每个成员放到 9 的倍数，cc/type.c layout_struct）。返回累计偏移终点。
 * X1-T1 曾把位 0 基类的成员平铺进派生类：装载器 hirl_member_ok 只认「基指针所指结构体在该
 * 偏移上有类型兼容的字段」——位 i>0 基的子对象 MEMBER（`&(p->__base1)`、`this_->__base1.b`）
 * 与含零偏移中间跳的路径（`&(p->__base.__base1)`）都要求派生类里真有 `struct(B)` 字段，
 * 平铺给不出。改为嵌套后，全零路径的继承成员访问由 ir_member_base 包 CONV NONE 到声明类。
 * 空基照发（零尺寸成员装载端按 9 计，DEF-X1-EMPTYBASE-LAYOUT-01）。 */
static int ir_struct_fields(ClassInfo *ci, char **fields, int *nf) {
    int off = 0;

    if (ci->nvslots > 0 && !ci->base) {
        /* X1-T2-a：虚根类 C 结构体首两字段（与降级 C `struct X { X_v* __vtbl;
         * void* __owner; … }` 一致）——__vtbl 表指针位 0（单继承零 this 调整）、
         * __owner 完整对象回指位 9；成员从 18 起（sema class_size_r 同账）。 */
        *fields = lo_printf("%s __vtbl:ptr(struct(%s_v)):%d", *fields, l_flat(ci->key), off);
        (*nf)++;
        off += 9;
        *fields = lo_printf("%s __owner:ptr(void):%d", *fields, off);
        (*nf)++;
        off += 9;
    }
    for (int b = 0; b < ci->nbases; b++) {
        ClassInfo *bi = ir_class(ci->bases[b]);

        *fields = lo_printf("%s %s:struct(%s):%d", *fields,
            b == 0 ? "__base" : lo_printf("__base%d", b), l_flat(bi->key), off);
        (*nf)++;
        off += ir_key_span(ci->bases[b]);
    }
    for (int i = 0; i < ci->nmems; i++) {
        /* X1-T1p（2026-12-19）：char/bool 成员放行——STRUCT 行 tytok=char/bool；
         * 消费端 load_mem/store_mem 按类型 LB/SB 窄化既有（F3-a 第十片 CHAR-BOOL 面）。
         * 成员槽位仍是 9 对齐（layout_struct：char 的自然 1 对齐不用于成员放置）。 */
        off = ir_al9(off);
        *fields = lo_printf("%s %s:%s:%d", *fields, ci->mems[i].name,
            ir_type_tok(ci->mems[i].ty), off);
        (*nf)++;
        off += ir_type_size(ci->mems[i].ty);
    }
    return off;
}

static void ir_emit_struct(ClassInfo *ci) {
    int nf = 0;
    char *fields = lo_strdup("");

    if (ci->nvslots > 0) {
        /* X1-T2-a：X_v 表结构行（降级 C `struct X_v { const char *__ti; 槽 fn 指针… }`；
         * __ti 串指针位 0、各虚槽 fn 指针按 9 步进；槽名 = 方法名，与降级 C 同名）。 */
        char *vfs = lo_strdup("");
        for (int k = 0; k < ci->nvslots; k++) {
            vfs = lo_printf("%s %s:ptr(void):%d", vfs, ci->vslots[k],
                9 * (k + 1));
        }
        ir_emit_line("STRUCT %s_v 0 %d __ti:ptr(char):0%s",
            l_flat(ci->key), ci->nvslots + 1, vfs);
    }
    ir_struct_fields(ci, &fields, &nf);
    ir_emit_line("STRUCT %s 0 %d%s", l_flat(ci->key), nf, fields);
}

/* int 全局：初值须是常量表达式（降级 C 里它由 trirv_cc 常量折叠，这里直接求值）。 */
static void ir_emit_user_global(const char *name, CType *ty, Node *init) {
    int ok = 0;
    long long v = 0;

    if (!ty || type_kind(ty) != TY_INT) {
        ir_fail("非 int 的全局定义");
    }
    if (init) {
        v = sema_const_int(init, &ok);
        if (!ok) {
            ir_fail("非常量的全局初值");
        }
    }
    ir_emit_line("GLOB %s int 9 0 %s", name, ir_word_hex(v));
}

int cpp_ir_emit(Sema *S, Node *tu, const char *out_path) {
    FILE *fp;
    Scope *root;
    Node **order;
    int i, n, ns;
    int *seq; /* _ti 发射序（虚类在前）在类序表 order 里的下标 */

    IR_NLINE = 0;
    IR_FNS = 0;
    IR_NODES = 0;
    IR_FAILED = 0;
    IR_FAIL_WHY = NULL;
    if (S->eh_flag) {
        ir_fail("带异常处理的 TU");
        return ir_fail_exit();
    }
    l_dc_reset();
    ir_dc_reset(); /* X1-T2-a：本 TU 的 __dc 注册序号从 1 起（与降级 C 的 l_dc_reset 并列） */
    l_eh_reset_tu();
    l_ctor_names_build(S, tu->a); /* 与 lower_tu_run 同：ctor 重载命名表 + mname 兜底 */
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) {
            continue;
        }
        ClassInfo *ci = sema_find_class(S, ir_ckey(cd));
        if (!ci) {
            continue;
        }
        for (Node *m = ci->methods; m; m = m->next) {
            if (m->mname) {
                continue;
            }
            m->mname = (m->f2 == 1 && m->s2) ? lo_strdup(m->s) : mangle_method(ci->key, m);
        }
    }
    for (i = 0; i < S->nfuncs; i++) {
        if (!S->funcs[i]->mname) {
            S->funcs[i]->mname = mangle_function(S->funcs[i]);
        }
    }
    root = sema_scope_new(NULL);
    for (Node *g = tu->c; g; g = g->next) {
        if (g->k == NK_VARDECL) {
            sema_sc_declare(root, g->s, g->ty);
        }
    }

    order = l_class_order(S, tu->a, &n);
    ir_emit_line("HIR 1");
    for (i = 0; i < n && !IR_FAILED; i++) {
        ir_emit_struct(ir_class(ir_ckey(order[i])));
    }
    if (IR_FAILED) {
        return ir_fail_exit();
    }
    /* _ti 的发射序（X1-T2-a）：降级 C 的全局序是两段——l_emit_vtbls 先按类序发全部虚类的
     * X_vt（全零，ctor 运行时赋槽）+ X_ti，emit_globals 再按类序发非虚类的 X_ti + X_tiid；
     * 虚类无 _tiid（运行期 vptr->__ti 指针比较取代静态 id）。非虚类声明在虚类之前时两段序
     * ≠ 逐类序：字符串池（C 文本里字面量按出现序入池）与数据地址都随之不同，所以串与
     * GLOB 都按这个序发。tiid 序号按全类序推进（虚类只跳发射不跳号），值 = 序号 × 11。 */
    seq = malloc(sizeof(int) * (size_t)(n ? n : 1));
    if (!seq) {
        ir_bug("类序表内存");
    }
    ns = 0;
    for (i = 0; i < n; i++) {
        ClassInfo *vci = sema_find_class(GS, ir_ckey(order[i]));

        if (vci && vci->nvslots > 0) {
            seq[ns++] = i;
        }
    }
    for (i = 0; i < n; i++) {
        ClassInfo *vci = sema_find_class(GS, ir_ckey(order[i]));

        if (!vci || vci->nvslots == 0) {
            seq[ns++] = i;
        }
    }
    /* 每类一条串（类名 + 两个 NUL，与 C 路径字面量的存储一致） */
    for (i = 0; i < ns; i++) {
        ir_emit_line("STR %d %s", (int)strlen(ir_ckey(order[seq[i]])) + 2,
            ir_bytes_hex(ir_ckey(order[seq[i]]), 2));
    }
    for (i = 0; i < ns; i++) {
        const char *key = ir_ckey(order[seq[i]]);
        ClassInfo *vci = sema_find_class(GS, key);
        int virt = vci && vci->nvslots > 0;

        if (virt) {
            ir_emit_line("GLOB %s_vt struct(%s_v) %d 0 %s", l_flat(key),
                l_flat(key), 9 * (vci->nvslots + 1), ir_bytes_hex("", 9 * (vci->nvslots + 1)));
            /* X1-T2-b-2a：附加虚表（降级 C `struct <根>_v X_vt<seq>;`，在 X_vt 之后、X_ti 之前）。
             * l_extra_vts 序 = 直接基 i>0 的链根在前、基子树里的嵌套虚根在后；全零初值
             * （ctor 运行时赋槽），类型 / 尺寸 = 挂点虚根的表结构（只含根槽 + __ti）。 */
            {
                ExtraVt vts[S_MAX_MEMBERS];
                int nvt = l_extra_vts(GS, vci, vts, S_MAX_MEMBERS);

                for (int v = 0; v < nvt; v++) {
                    ClassInfo *ri = sema_find_class(GS, vts[v].root);

                    if (!ri) {
                        ir_bug("附加虚表的虚根未登记");
                    }
                    ir_emit_line("GLOB %s_vt%d struct(%s_v) %d 0 %s", l_flat(key), vts[v].seq,
                        l_flat(vts[v].root), 9 * (ri->nvslots + 1), ir_bytes_hex("", 9 * (ri->nvslots + 1)));
                }
            }
        }
        ir_emit_line("GLOB %s_ti array(%d,char) %d 0 %s", l_flat(key),
            (int)strlen(key) + 1, (int)strlen(key) + 1,
            ir_bytes_hex(key, 1));
        if (!virt) {
            ir_emit_line("GLOB %s_tiid int 9 0 %s", l_flat(key), ir_word_hex((seq[i] + 1) * 11));
        }
    }
    free(seq);
    for (Node *g = tu->c; g && !IR_FAILED; g = g->next) {
        if (g->k != NK_VARDECL) {
            continue;
        }
        ir_emit_user_global(g->s, g->ty, g->a);
    }
    for (Node *sd = tu->d; sd && !IR_FAILED; sd = sd->next) {
        ir_emit_user_global(lo_printf("%s_%s", l_flat(sd->s2), sd->s), sd->ty, sd->a);
    }
    if (IR_FAILED) {
        return ir_fail_exit();
    }

    for (Node *cd = tu->a; cd && !IR_FAILED; cd = cd->next) {
        if (cd->forward) {
            continue;
        }
        ir_emit_methods(S, cd, root);
        ir_emit_thunks(S, cd, root); /* X1-T2-b-2a：附加虚表的 thunk 紧跟本类方法（同 lower_tu_run） */
    }
    for (Node *cd = tu->a; cd && !IR_FAILED; cd = cd->next) {
        if (cd->forward) {
            continue;
        }
        ir_emit_ctors(S, cd, root);
    }
    if (!IR_FAILED) {
        ir_emit_free_funcs(S, root);
        /* X1-T2-a：main「先降后发」——建树时收集本 TU 的 __dc_N 注册，helper 先发、
         * main 文本最后写（与降级 C 的 build_main→l_dc_flush→emit(main) 同序）。 */
        ir_emit_main(S, tu, root);
    }
    if (IR_FAILED) {
        return ir_fail_exit();
    }
    ir_emit_line("END");

    fp = fopen(out_path, "w");
    if (!fp) {
        perror(out_path);
        return 2;
    }
    for (i = 0; i < IR_NLINE; i++) {
        fputs(IR_LINES[i], fp);
        fputc('\n', fp);
    }
    fclose(fp);
    fprintf(stderr, "CPPIR fns=%d nodes=%d\n", IR_FNS, IR_NODES);
    return 0;
}
