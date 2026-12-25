// clang-format off
/* be_link_types.h — SPLIT-CC SPLIT-2c 2c-0：LinkState/Label/LHash 类型与 LH_SLOTS/LHP 宏
 * （原 be_asm.c:24–93，原位 include 以保持匿名 typedef 序号不变；LINK 实例留 be_asm.c）。 */
#ifndef TRV_BE_LINK_TYPES_H
#define TRV_BE_LINK_TYPES_H
#include "be_shared.h"

typedef struct { char*name; int idx; } Label;
/* 0.1.20：标签名→LABS 下标开放寻址哈希。自举 stage2 的 assemble_all
 * 旧实现每次分支/&符号都线性扫 7 万标签 → O(n²)，guest 5e9 步仍未
 * 汇编完；哈希后每次 O(1)。 */
typedef struct { int **blk; int nblk; int cap; } LHash;
#define LH_SLOTS 243
#define LHP(h,i) ((h)->blk[(unsigned)(i)/LH_SLOTS]+(unsigned)(i)%LH_SLOTS)
/* ---- 模块状态 LINK（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 LINK.<成员>（不写 CX.xxx->）。 */
typedef struct LinkState {
    Label *LABS;
    int NLAB;
    LHash LBL_H;
    LHash PL_H;
    /* 0.1.16：上一轮计数标签（前向 &func 引用在当轮 LABS 尚未出现——
     * 旧实现按 7 槽保守上界，编码期实际 2 槽 → 后续标签整体偏移，
     * 跳转落到函数中间。计数期用上一轮位置即可收敛到编码布局。） */
    Label *PLABS;
    int NPLAB;
    /* 弱别名表（2026-11-22 A6 最小弱符号）：ALIAS a → b（#pragma weak a = b）。
     * 语义=名称映射：引用 a 在汇编期解析到 b 的地址；若合并符号空间另有 a 的
     * 强定义（如平台自带 strchr），add_label 先到先得于 a 本名 → 强定义自然
     * 覆盖别名（后者仅在无强定义时由引用按别名命中）。musl weak_alias 形态。
     * 全局符号/弱全局变量不支持（记账）。 */
    char **ALIAS_NAMES;
    char **ALIAS_REAL;
    int NALIAS;
    int CAPALIAS_N;
    int CAPALIAS_R;   /* 双容量独立（共享 cap 的 GROW 对会漏分配——实证） */
    /* ============ TRVO 中间格式导入 ============
     * -l xxx.trvo：读回先前导出的目标文件。函数汇编体进独立缓冲 TVO_OUT
     * （两遍 gen 会清 OUT，TVO_OUT 在 assemble_all 之前统一 append），
     * 函数登记 FNS（fbody=NULL 标记"体已在 TVO_OUT"，gen_func 跳过），
     * 标签计数续接（LBLBASE），全局/字符串地址由既有分配器统一排布。 */
    char **TVO_OUT;
    int NTVO;
    int CAPTVO;
    int TVO_SEQ;   /* 导入单元序号：标签改写 _L<n> -> _X<seq>_<n> */
    char *TVO_LINE;
    size_t CAPTVO_LINE;
    /* 导入单元的 static 函数改名 _XF<unit>_<name>：定义标签与单元内引用（直接调用、取址）
     * 同改，不进全局命名空间。此前 static 函数被当全局符号导出：不同单元的同名 static
     * 假重复链接错；主单元调用未定义的外部函数时被库里的同名 static 静默绑上
     * （2026-12-05 实测：nope() 链到了别单元的 static nope）。按标识符词边界匹配。 */
    char *TVO_ST;
    int NTVO_ST;
    int CAPTVO_ST;
    int TVO_UNIT;   /* 名字定长 64 字一档 */
    /* ============ 链接期未定义引用检测 ============
     * 拼接完成后（所有翻译单元的 FNS 已合表），逐函数扫调用点：
     * callee 既非 syscall、又无定义、又不是本函数形参（函数指针形参走
     * 间接调用路径）、也不是全局变量 —— 就是未定义引用。
     * 对齐 gcc 链接器的 undefined reference 报错。 */
    const char **UNDEF_PARAMS;
    int NUNDEF_PARAMS;
    /* TRV2 发射用：函数地址常量展开段记录（slot 起止 + 标签槽） */
    int *SYM_S;
    int *SYM_E;
    int *SYM_LBL;
    int NSYM;
    int CAPSYM;
    /* ARCH-TRAMPO：veneer LUI 槽位随流重写表（槽号 + 目标标签槽）。 */
    int *SYMRAW_S;
    int *SYMRAW_L;
    int NSYMRAW;
    int CAPSYMRAW;
    Node **REL_Q;
    int REL_N;
    int REL_CAP;   /* 待释放节点队列（见下） */
} LinkState;
#endif /* TRV_BE_LINK_TYPES_H */
// clang-format on
