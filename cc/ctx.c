/* ctx.c —— SPLIT-CC ctx 子系统实现（CompileCtx/CX 与统一诊断出口）。
 *
 * 由 cc/cc.c 以 unity include 并入自举单 TU，保持 guest 单源路径；标准锁另按单文件编译 lint。
 * diag_init 在本独立编译单元不直接调用（cx_init 在 cc.c 调用），先忽略该头文件的 unused-function 告警。 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ctx.h"
#pragma GCC diagnostic pop

#include <stdarg.h>
#include <stdlib.h>

CompileCtx CX;

void cx_errorf(const char *fmt, ...) {
    va_list ap;
    if (!CX.diag.bad) {
        va_start(ap, fmt);
        diag_emitv(&CX.diag, DIAG_SEVERITY_ERROR, DIAG_CODE_GENERIC, fmt, ap);
        va_end(ap);
        if (diag_limit_hit(&CX.diag)) {
            diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LIMIT,
                "trirv_cc: too many errors, stopping\n");
            exit(1);
        }
    }
    CX.diag.bad = 1;
}

void err_gate(void) {
    if (CX.diag.count) {
        exit(1);
    }
}
