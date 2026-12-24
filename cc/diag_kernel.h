/* diag_kernel.h —— W5.2-5 / B5 C 与 C++ 共享诊断输出内核（2026-12-24）。
 *
 * 共享：严重级/类别码、错误计数与上限/级联状态（DiagState）、统一 stderr 输出入口
 * （diag_emit/diag_emitv）。默认诊断文本格式由调用方传入（与既有 C/C++ 文本逐字节相同）；
 * C 侧 err_bad/err_cap=20 的级联抑制与上限停机走本状态，C++ 侧保持首错 exit(2)，
 * 只共享输出核心与类别码。
 * 样式/自举约束：无位运算、无移位、无浮点、无新增 char 缓冲。 */
#ifndef CC_DIAG_KERNEL_H
#define CC_DIAG_KERNEL_H

#include <stdarg.h>
#include <stdio.h>

enum { DIAG_SEVERITY_ERROR = 1,
    DIAG_SEVERITY_WARNING = 2 };

enum {
    DIAG_CODE_GENERIC = 0,
    DIAG_CODE_PP = 1,
    DIAG_CODE_LEX = 2,
    DIAG_CODE_PARSE = 3,
    DIAG_CODE_SEMA = 4,
    DIAG_CODE_LIMIT = 5,
    DIAG_CODE_INTERNAL = 6
};

enum { DIAG_CAP_DEFAULT = 20 };

typedef struct {
    int count;
    int limit;
    int bad;
} DiagState;

static void diag_init(DiagState *d, int limit) {
    d->count = 0;
    d->limit = limit;
    d->bad = 0;
}

static int diag_emitv(DiagState *d, int severity, int code, const char *fmt, va_list ap) {
    (void)severity;
    (void)code;
    if (d != NULL && d->bad != 0) {
        return 0;
    }
    vfprintf(stderr, fmt, ap);
    if (d != NULL) {
        d->count++;
        d->bad = 1;
    }
    return 1;
}

static int diag_emit(DiagState *d, int severity, int code, const char *fmt, ...) {
    va_list ap;
    int emitted;
    va_start(ap, fmt);
    emitted = diag_emitv(d, severity, code, fmt, ap);
    va_end(ap);
    return emitted;
}

static int diag_limit_hit(const DiagState *d) {
    return d != NULL && d->limit > 0 && d->count >= d->limit;
}

#endif /* CC_DIAG_KERNEL_H */
