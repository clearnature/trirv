/* cpp_lower_switch.c —— 2026-12-05 第一档：switch 降级。对齐 cpp_lower.py
 * _stmt 的 Switch 分支。透传 C switch；每臂包 C 块（标签后不得直跟声明；
 * 块内 break 仍跳出 switch）；不自动 break——fallthrough 由源码决定。
 * 臂作用域=break 边界（LowerCtx.break_at），析构串由 l_exit_dtors 取。 */
#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>

char *l_switch_stmt(Node *s, LowerCtx *c, int is_const, const char *cvar) {
    char *parts = lo_strdup("");
    for (Node *arm = s->items; arm; arm = arm->next) {
        LowerCtx ac = *c;
        ac.store = l_store_child(c->store);
        ac.dtors = l_dtor_child(c->dtors);
        ac.break_at = ac.dtors;
        char *inner = l_stmts(arm->items, &ac, is_const);
        char *dt = l_scope_dtors(&ac);
        /* 标签发折叠后的整数字面量（对齐 cpp_lower.py）：后端不必支持常量表达式
         * ——trirv_cc 的 case 只认字面量；sema 已保证可折叠 */
        char *head;
        if (!arm->a) head = lo_strdup("default:");
        else {
            int cok = 0;
            long long cv = sema_const_int(arm->a, &cok);
            head = cok ? lo_printf("case %ld:", (long)cv)
                       : lo_printf("case %s:", l_expr(arm->a, c, 0));
        }
        char *one = lo_printf("%s { %s %s}", head, inner, dt);
        parts = parts[0] ? lo_printf("%s %s", parts, one) : one;
    }
    /* 控制表达式=临时量名（cvar，EH 两段式）或原表达式（臂降级之后求值） */
    char *ce = cvar ? lo_strdup(cvar) : l_expr(s->a, c, 0);
    return lo_printf("switch (%s) { %s }", ce, parts);
}
