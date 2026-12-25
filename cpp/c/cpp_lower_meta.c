/* cpp_lower_meta.c —— 0.1.6 P2：类序 DFS/拷贝 ctor 判定。
 * 对齐 cpp_lower.py visit 104-117 / _ctor_is_copy 266-272。 */
#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>

extern Sema *GS;



/* new 分配形态（Python _alloc_expr 223-228）：类专属 op new 接管 */
char *l_alloc_expr(const char *cf) {
    ClassInfo *ci = GS ? sema_find_class(GS, cf) : NULL;
    if (ci && ci->has_op_new)
        return lo_printf("%s_new(sizeof(struct %s))", cf, cf);
    return lo_printf("__tri_new(sizeof(struct %s))", cf);
}

/* ---- 虚根/槽族（Python 383-507）---- */

/* anc 是不是 cur 的基类：本类 → 各基子树深度优先（声明序）。DEF-MB-ISANCESTOR-01（T2-b-2 盘点核出）：
 * 此前只沿位 0 链（ci->base）——经位 i>0 基继承的类不算后代。读者三处同受影响：dynamic_cast<T*> 的
 * 可接受集（目标 ∪ 派生类，l_expr 与 X1 ir_dyncast）把合法的下行转换判成失败，catch (T&) 的匹配集
 * 把该类型的异常交给后面的臂。单继承下遍历序与链序相同。 */


/* 槽的声明 / 实现：本类 → 各基子树深度优先（声明序）。T2-b-0：此前只沿位 0 链
 * ——位 i>0 基声明、派生类未覆写的虚槽在表结构发射时「虚槽无声明」硬崩
 * （DEF-MB-ABSTRACT-01 的降级面）。单继承下遍历序与链序相同。 */
static Node *slot_dfs(Sema *S, const char *ckey, const char *slot,
                      int need_body, int depth) {
    if (!ckey || depth > S_MAX_CLASSES) return NULL;
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) return NULL;
    for (Node *m = ci->methods; m; m = m->next)
        if (!strcmp(m->s, slot) && (!need_body || m->b)) return m;
    for (int i = 0; i < ci->nbases; i++) {
        Node *m = slot_dfs(S, ci->bases[i], slot, need_body, depth + 1);
        if (m) return m;
    }
    return NULL;
}

Node *l_slot_decl(Sema *S, Node *cd, ClassInfo *ci, const char *slot) {
    (void)cd;
    return slot_dfs(S, ci->key, slot, 0, 0);
}

Node *l_slot_impl(Sema *S, Node *cd, ClassInfo *ci, const char *slot) {
    (void)cd;
    return slot_dfs(S, ci->key, slot, 1, 0);
}




/* 末语句是 return（可递归块）→ 尾 dtor/catch 清理是死代码。 */
