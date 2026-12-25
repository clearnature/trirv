// clang-format off
/* hir_loader.h — SPLIT-CC SPLIT-3：--hir 模块装载器共享记录类型（无 AST Node*）。 */
#ifndef TRV_HIR_LOADER_H
#define TRV_HIR_LOADER_H
#ifndef TRV_HIR_LOADER_UNITY
#include "hir.h"
#endif
typedef struct HirlStr { int len; char *hex; } HirlStr;
typedef struct HirlStructEnt { char *tag; Type *ty; int is_union; int complete; } HirlStructEnt;
struct HirlRec {
    char *name;
    Type *ret_adt;
    HirFunction hfn;
    HirCtx *hc;
    char **slot_names;
    char **pnames;
    char **ptypes;
    Type **ptys;
    int nparams, variadic, is_static;
    HirNode **nodes;
    int nnode, capnode;
    int got_root;
    int *edge_from;      /* NODE 下标 → 它的子节点号在 child[] 里的区段起点；末尾多一格放哨兵 */
    int *child;          /* 子节点号（a、b、c、CALL 实参），按下标连续存放 */
    int nchild, capchild, capfrom;
};
#endif /* TRV_HIR_LOADER_H */
// clang-format on
