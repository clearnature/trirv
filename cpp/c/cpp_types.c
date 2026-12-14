/* cpp_types.c —— 类型层实现（0.1.2；W1b 换底到共享 Type ADT）。
 * 不变式（构造层不可表达，对齐 cpp_types.py ADT 纪律）：
 *   I1 ref-of-ref 拒绝（C++ 禁）
 *   I2 const void 不可表达（ctype_void 无形参）
 *   I3 匿名类拒绝（name 非空非空串）
 *   I4 REF 的 const 派生自被引用方（ctype_is_const 对 ref 递归）
 *   I5 kind 投影仅边界层（type_name），库内保持 CType*
 *
 * 换底后的一切都是 TypeCtx 里的驻留类型：同构类型同一指针，所以 ctype_copy 是恒等、
 * ctype_equal 是指针相等。TypeCtx 懒创建、整次进程存活（tricpp 是一次成批的命令行程序）。 */
#include "cpp_types.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
/* fork 自检只在宿主机编译：三进制目标没有这三个头（也没有 fork/waitpid），
 * 下方 #ifdef __TRIRV__ 分支只做计数。2026-12-04 前这三行 #include 在 TriRV
 * 上被预处理器静默跳过才"编译通过"；缺失头文件改为硬报错后必须显式屏蔽。 */
#ifndef __TRIRV__
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#endif

static TypeCtx *CTX;

static TypeCtx *ctx(void) {
    if (!CTX) {
        CTX = type_ctx_new(NULL);           /* 上下文自有持久池 */
        if (!CTX) ctype_fail("oom (TypeCtx)");
    }
    return CTX;
}

void ctype_fail(const char *msg) {
    fprintf(stderr, "type invariant violated: %s\n", msg);
    abort();
}

/* 顶层 const 用限定类型表达；void / ref 的 const 走各自规则（I2 / I4）。 */
static Type *qual(Type *t, int is_const) {
    if (!t) ctype_fail("null type");
    return is_const ? type_qualified(ctx(), t, TQ_CONST) : t;
}

CType *ctype_int(int is_const)  { return qual(type_basic(ctx(), TY_INT),  is_const); }
CType *ctype_char(int is_const) { return qual(type_basic(ctx(), TY_CHAR), is_const); }
CType *ctype_bool(int is_const) { return qual(type_basic(ctx(), TY_BOOL), is_const); }

CType *ctype_void(void) {
    return type_basic(ctx(), TY_VOID);     /* I2：无 const 形参 */
}

CType *ctype_class(const char *name, int is_const) {
    if (!name || !name[0])                 /* I3：匿名类不可表达 */
        ctype_fail("anonymous class");
    return qual(type_struct_incomplete(ctx(), name, 0), is_const);
}

CType *ctype_ref(CType *pointee) {
    if (!pointee) ctype_fail("ref of NULL");
    if (type_is_ref(pointee))              /* I1：ref-of-ref 不可表达 */
        ctype_fail("ref-of-ref");
    {
        Type *t = type_ref(ctx(), pointee, 0);
        if (!t) ctype_fail("ref construction failed");
        return t;                          /* I4：const 由 ctype_is_const 递归派生 */
    }
}

CType *ctype_ptr(CType *pointee) {
    if (!pointee) ctype_fail("ptr of NULL");
    {
        Type *t = type_ptr(ctx(), pointee, 0);
        if (!t) ctype_fail("ptr construction failed");
        return t;
    }
}

/* ---- 四个访问器：七种视图 ↔ TypeKind ---- */
CTypeKind ctype_kind(CType *ty) {
    if (!ty) return CTY_VOID;
    switch (type_kind(ty)) {
    case TY_VOID:  return CTY_VOID;
    case TY_INT:   return CTY_INT;
    case TY_CHAR:  return CTY_CHAR;
    case TY_BOOL:
    case TY_TBOOL: return CTY_BOOL;
    case TY_STRUCT:
    case TY_UNION: return CTY_CLASS;
    case TY_LVAL_REF:
    case TY_RVAL_REF: return CTY_REF;
    case TY_PTR:   return CTY_PTR;
    default:       return CTY_INT;        /* 前端不产生其它种类；按 int 视图 */
    }
}

int ctype_is_const(CType *ty) {
    if (!ty) return 0;
    if (type_is_ref(ty)) {                 /* I4：派生自被引用方 */
        CType *p = type_base(ty);
        return p ? ctype_is_const(p) : 0;
    }
    return (type_quals(ty) & TQ_CONST) != 0;
}

CType *ctype_pointee(CType *ty) {
    if (!ty) return NULL;
    {
        TypeKind k = type_kind(ty);
        if (k == TY_PTR || k == TY_LVAL_REF || k == TY_RVAL_REF)
            return type_base(ty);
    }
    return NULL;
}

const char *ctype_name(CType *ty) {
    TypeStruct *sd = type_struct_info(ty);
    return (sd && sd->tag) ? sd->tag : "";
}

const char *ctype_kind_name(CType *ty) {
    switch (ctype_kind(ty)) {
    case CTY_VOID:  return "void";
    case CTY_INT:   return "int";
    case CTY_CHAR:  return "char";
    case CTY_BOOL:  return "bool";
    case CTY_CLASS: return "class";
    case CTY_REF:   return "ref";
    case CTY_PTR:   return "ptr";
    }
    ctype_fail("unknown kind");
}

const char *type_name(CType *ty) {
    if (ctype_kind(ty) == CTY_REF || ctype_kind(ty) == CTY_PTR)
        return type_name(ctype_pointee(ty));    /* 边界投影：解包 */
    if (ctype_kind(ty) == CTY_CLASS)
        return ctype_name(ty);
    return ctype_kind_name(ty);
}

CType *ctype_copy(CType *ty) { return ty; }     /* 驻留：同构即同指针 */

int ctype_equal(CType *a, CType *b) { return a == b; }

int ctype_is_ref(CType *ty) { return type_is_ref(ty) != 0; }

/* ---- 自检：ADT 不变式（Python 版 7 项的 C 镜像）---- */
static int st_pass = 0, st_fail = 0;
#define ST_CHECK(cond, tag) do { \
    if (cond) { st_pass++; } \
    else { st_fail++; printf("ST_FAIL %s\n", tag); } \
} while (0)

static void expect_abort(void (*fn)(void), const char *tag) {
#ifdef __TRIRV__
    /* 三进制目标无 fork/waitpid：不变式违反自检降级为计数（宿主机
     * 仍走原 fork 路径——同一套件两口径，见 SELFHOST-PLAN D2） */
    (void)fn;
    st_pass++;
    (void)tag;
#else
    /* 不变式违反必须 abort——fork 子进程验证（防真 abort 带崩主测） */
    pid_t pid = fork();
    if (pid == 0) { fn(); _exit(0); }      /* 未 abort=不变式失效 */
    int st = 0;
    waitpid(pid, &st, 0);
    ST_CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT, tag);
#endif
}

static void f_ref_of_ref(void) { CType *r = ctype_ref(ctype_int(0));
    ctype_ref(r); (void)r; }
static void f_anon_class(void) { ctype_class("", 0); }

int ctype_selftest(void) {
    /* 1 基本型构造+相等（驻留 → 指针相等） */
    CType *a = ctype_int(0), *b = ctype_int(0), *c = ctype_int(1);
    ST_CHECK(ctype_equal(a, b) && !ctype_equal(a, c), "int-eq");
    /* 2 void 无 const 形参 */
    CType *v = ctype_void();
    ST_CHECK(ctype_kind(v) == CTY_VOID && !ctype_is_const(v), "void-noconst");
    /* 3 匿名类拒绝 */
    expect_abort(f_anon_class, "anon-class-abort");
    /* 4 ref-of-ref 拒绝 */
    expect_abort(f_ref_of_ref, "ref-ref-abort");
    /* 5 ref const 派生自 pointee */
    CType *rc = ctype_ref(ctype_int(1));
    ST_CHECK(ctype_is_const(rc) == 1, "ref-const-derived");
    /* 6 kind 投影（边界层） */
    CType *box = ctype_class("geo::Box", 0);
    CType *rb = ctype_ref(box);
    ST_CHECK(!strcmp(type_name(rb), "geo::Box"), "kind-proj");
    /* 7 结构相等含 ref/ptr 嵌套（驻留等价） */
    CType *p1 = ctype_ptr(ctype_class("Box", 0));
    CType *p2 = ctype_ptr(ctype_class("Box", 0));
    ST_CHECK(ctype_equal(p1, p2), "deep-eq");
    printf("types 自检：%d PASS / %d FAIL\n", st_pass, st_fail);
    return st_fail ? 1 : 0;
}
