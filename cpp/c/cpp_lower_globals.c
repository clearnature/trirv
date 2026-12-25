#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>

static void emit_globals(Sema *S, Node *gdecls, Node *sdefs) {
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    for (Node *g = gdecls; g; g = g->next) {
        if (g->k != NK_VARDECL) continue;
        char *base = lo_strdup(type_name(g->ty));
        if (g->a)
            lo_emit_unit(lo_printf("%s %s = %s;", base, g->s,
                                   l_expr(g->a, &c, 0)));
        else
            lo_emit_unit(lo_printf("%s %s;", base, g->s));
    }
    if (S->eh_flag) {
        lo_emit_unit("int __ex_active = 0;");
        lo_emit_unit("int __ex_obj = 0;");
        lo_emit_unit("int __ex_ti = 0;");
        lo_emit_unit("int __ex_sz = 0;");      /* 类异常对象字节数（int 异常=0） */
        lo_emit_unit("char __ex_buf[72];");
    }
    for (Node *sd = sdefs; sd; sd = sd->next) {
        char *base = lo_strdup(type_name(sd->ty));
        char *nm = lo_printf("%s_%s", l_flat(sd->s2), sd->s);
        if (sd->a)
            lo_emit_unit(lo_printf("%s %s = %s;", base, nm,
                                   l_expr(sd->a, &c, 0)));
        else
            lo_emit_unit(lo_printf("%s %s;", base, nm));
    }
}


void l_emit_globals(Sema *S, Node *tu) {
    emit_globals(S, tu->c, tu->d);
}

void l_emit_eh_prologue(Sema *S) {
    if (!S->eh_flag) return;
    lo_emit_unit("void __throw(int v, int ti) { __ex_obj = v; "
                 "__ex_ti = ti; __ex_sz = 0; __ex_active = 1; }");
    lo_emit_unit("void __throw_obj(void *p, int sz, int ti) { int *s = p; "
                 "int *d = (int*)__ex_buf; int i = 0; "
                 "while (i * 9 < sz) { d[i] = s[i]; i = i + 1; } "
                 "__ex_obj = (int)__ex_buf; __ex_ti = ti; __ex_sz = sz; "
                 "__ex_active = 1; }");
    /* handler 入口快照：把在飞异常对象复制进本站点缓冲（臂内再抛类异常
     * 不会覆盖被处理对象；bare rethrow 重抛的仍是原对象） */
    lo_emit_unit("void __ex_snap(char *d) { int i = 0; "
                 "while (i < __ex_sz) { d[i] = __ex_buf[i]; i = i + 1; } }");
    /* 析构包装器的 terminate 出口（[except.terminate]：展开中析构体再抛） */
    lo_emit_unit("void exit(int code);");
}
