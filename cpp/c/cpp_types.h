/* cpp_types.h —— C 移植类型层（0.1.2；W1b 换底：CType 就是共享 Type ADT）。
 * 对齐 cpp/src/cpp_types.py：非法组合在构造层不可表达——
 * TypeError_ 对应 C 侧 ctype_fail()（编译器不变式违反=abort）。
 * L7：常量集中 cpp_c_constants.h。
 *
 * W1b（M4-04）：表示层从私有结构体换成 trirv_type.h 的 Type；本文件只保留
 * C++ 前端的七种视图（CTypeKind）与四个访问器。字段直取在 W1a-2 已清零。 */
#ifndef CPP_TYPES_H
#define CPP_TYPES_H

#include <stddef.h>

#include "trirv_type.h"   /* Type / TypeCtx / TQ_* / type_* API */

typedef enum {
    CTY_VOID, CTY_INT, CTY_CHAR, CTY_BOOL, CTY_CLASS, CTY_REF, CTY_PTR
} CTypeKind;

typedef Type CType;       /* 前端仍说 CType；表示就是共享 ADT */

/* 只读访问器（W1a-2 收口；W1b 起映射到 TypeKind / type_quals）。 */
CTypeKind ctype_kind(CType *ty);
int ctype_is_const(CType *ty);
CType *ctype_pointee(CType *ty);
const char *ctype_name(CType *ty);

/* 构造函数（不变式在此强制） */
CType *ctype_int(int is_const);
CType *ctype_char(int is_const);
CType *ctype_bool(int is_const);
CType *ctype_void(void);                 /* const void 不可表达（无形参） */
CType *ctype_class(const char *name, int is_const);   /* 匿名类不可表达 */
CType *ctype_ref(CType *pointee);        /* ref-of-ref 不可表达 */
CType *ctype_ptr(CType *pointee);

/* 投影（lower/mangle 边界层专用；库内一律保持 CType*） */
const char *ctype_kind_name(CType *ty);
const char *type_name(CType *ty);        /* 'int'/'char'/'bool'/'void'/类名 */
CType *ctype_copy(CType *ty);            /* 驻留后 = 恒等（保留调用点语义） */
int ctype_equal(CType *a, CType *b);     /* 驻留后 = 指针相等 */
int ctype_is_ref(CType *ty);

/* 不变式违反出口（编译器 bug=abort，非用户错误） */
_Noreturn void ctype_fail(const char *msg);

/* 自检（0.1.2 TDD：ADT 不变式 7 项 Python 版的 C 镜像） */
int ctype_selftest(void);

#endif /* CPP_TYPES_H */
