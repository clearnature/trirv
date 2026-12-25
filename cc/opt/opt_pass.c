// clang-format off
/* opt_pass.c — SPLIT-CC SPLIT-3：G-M3-1 优化 Pass 插入点（空链）与前后独立校验。 */
#ifndef TRV_OPT_PASS_UNITY
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../cg/be_shared.h"
#include "../cg/be_cg_types.h"
#include "../cg/trirv_isa.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
typedef struct { const char *who; int stage_bad; const char *last; } RecDiag;
enum { HIR_CLOSED = 0, HIR_S2_CONCAT = 3 };
extern RecDiag HIRV_DG_PASS_PRE;
extern RecDiag HIRV_DG_PASS_POST;
extern int hir_verify_stage(const void *obj, int want, RecDiag *dg);
#endif
/* G-M3-1：优化 Pass 插入点（rec_concat_blocks 之后、rec_finalize 之前）。
 * M3 当前无启用的优化 Pass，链为空；但空链也必须显式存在，且前后各过一遍独立校验：
 *   pre  = 整程序 S2-CONCAT 记录流（层 1 + 跨块层 2）必须 CLOSED，否则不进入 Pass；
 *   pass = 未来的记录级 Pass 在此串联（不得经 rec_text；新增 Pass 前先过 G-M3-1 自噬）；
 *   post = Pass 后同阶段再校一遍，非 CLOSED 即拒绝并中止编译（非 strict 也返回 1，不写产物）。
 * 空链时两次校验都只读不改，产物与无插入点逐字节相同。 */
static void hir_pass_chain(void){
    /* G-M3-1 PASS-CHAIN（M3 无启用优化 Pass；首个 Pass 接入时保持前后独立校验） */
}
static int hir_pass_gate(void){
    int pre = hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_PRE);
    if(pre != HIR_CLOSED){
        fprintf(stderr, "trirv_cc: HIR pass-chain pre-check failed（S2-CONCAT 记录流不合法）\n");
        return 0;
    }
    hir_pass_chain();
    int post = hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_POST);
    if(post != HIR_CLOSED){
        fprintf(stderr, "trirv_cc: HIR pass-chain post-check failed（优化 Pass 弄坏了记录流）\n");
        return 0;
    }
    return 1;
}

// clang-format on
