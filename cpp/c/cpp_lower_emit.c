/* cpp_lower_emit.c —— 0.1.6 P2：arena/类型渲染/输出装配基座。
 * 对齐 cpp_lower.py 27-62 / 559-568 + cpp_emit.py 装配规则。 */
#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>









/* ---- 名字/类型渲染 ---- */




CType *l_obj_as_ref(CType *ty) {
    /* 按值类形参保持值语义；引用形参本身是 CTY_REF（对齐 Python 0.1.35）。 */
    return ty;
}

/* 对齐 cpp_lower.py has_call：物化两步发射判定 */
