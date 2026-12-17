/* cpp_ir_emit.c —— X1-T0a 的 C++ 前端 → Typed-HIR 文本生产者（M4 领地，RFC-M4-02）。
 *
 * 只在 TRV_CPP_IR=1 时由 tricpp 调（缺省 0 仍走 C 文本路径，见 tricpp.c）。
 * T0a 楔子范围：main 体恰为「int 局部 <- 非负整数字面量」+「return <二元表达式>」，
 * 二元操作数限于非负整数字面量与那个局部、运算符 + - * / %。其余形态诚实拒绝（非零退出、
 * 不写 C 文本也不写 .hir），禁止静默回退（G-NOT-VACUOUS）。
 * 输出规范文本 HIR 1（消费者：trirv_cc --hir，见 cc/cc.c hirl_boot）。
 * 自举子集：纯 ISO C，无 VLA、无二元位运算。 */
#include "cpp_lower.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ir_streq(const char *a, const char *b) {
    if (!a || !b) {
        return 0;
    }
    return strcmp(a, b) == 0;
}

/* 叶操作数：非负 int 字面量或该局部名（ID）。返回 0 = 合法。 */
static int ir_leaf_ok(Node *e, const char *slot_name) {
    if (!e) {
        return 0;
    }
    if (e->k == NK_NUM) {
        return e->num >= 0 && e->num <= 2147483647L;
    }
    if (e->k == NK_ID) {
        return ir_streq(e->s, slot_name);
    }
    return 0;
}

/* 返回 0 = 写出成功；非 0 = 本形状不在 T0a 楔子范围（不写任何产物）。 */
int cpp_ir_emit(Sema *S, Node *tu, const char *out_path) {
    Node *body;
    Node *s0, *s1;
    const char *op;
    Node *lhs, *rhs;
    FILE *fp;
    (void)S;
    body = tu->main_body;
    if (body && body->k == NK_BLOCK) {
        body = body->items;
    }
    if (!body) {
        return 1;
    }
    s0 = body;
    s1 = s0->next;
    if (!s1 || s1->next) {
        return 1;
    }
    if (s0->k != NK_VARDECL || s1->k != NK_RETURN) {
        return 1;
    }
    if (!s0->s || !s0->a || s0->a->k != NK_NUM) {
        return 1;
    }
    if (type_kind(s0->ty) != TY_INT) {
        return 1;
    }
    if (s0->a->num < 0 || s0->a->num > 2147483647L) {
        return 1;
    }
    if (!s1->a || s1->a->k != NK_BIN) {
        return 1;
    }
    lhs = s1->a->a;
    rhs = s1->a->b;
    if (!ir_leaf_ok(lhs, s0->s) || !ir_leaf_ok(rhs, s0->s)) {
        return 1;
    }
    if (ir_streq(s1->a->s, "+")) {
        op = "ADD";
    } else if (ir_streq(s1->a->s, "-")) {
        op = "SUB";
    } else if (ir_streq(s1->a->s, "*")) {
        op = "MUL";
    } else if (ir_streq(s1->a->s, "/")) {
        op = "DIV";
    } else if (ir_streq(s1->a->s, "%")) {
        op = "REM";
    } else {
        return 1;
    }
    fp = fopen(out_path, "w");
    if (!fp) {
        return 2;
    }
    fprintf(fp, "HIR 1\n");
    fprintf(fp, "FUNC main int 0 0 0\n");
    fprintf(fp, "SLOT 0 local int 9 %s\n", s0->s);
    /* 局部初始化：CONST 值 → LOCAL → STORE */
    fprintf(fp, "NODE 0 CONST - int -1 %ld -1 -1 -1\n", s0->a->num);
    fprintf(fp, "NODE 1 LOCAL - int 0 0 -1 -1 -1\n");
    fprintf(fp, "NODE 2 STORE - - -1 0 1 0 -1\n");
    /* return 表达式：2 个叶 + BIN */
    if (lhs->k == NK_NUM) {
        fprintf(fp, "NODE 3 CONST - int -1 %ld -1 -1 -1\n", lhs->num);
    } else {
        fprintf(fp, "NODE 3 LOCAL - int 0 0 -1 -1 -1\n");
    }
    if (rhs->k == NK_NUM) {
        fprintf(fp, "NODE 4 CONST - int -1 %ld -1 -1 -1\n", rhs->num);
    } else {
        fprintf(fp, "NODE 4 LOCAL - int 0 0 -1 -1 -1\n");
    }
    fprintf(fp, "NODE 5 BIN %s int -1 0 3 4 -1\n", op);
    fprintf(fp, "NODE 6 RETURN - - -1 0 5 -1 -1\n");
    fprintf(fp, "NODE 7 SEQ - - -1 0 2 6 -1\n");
    fprintf(fp, "ROOT 7\n");
    fprintf(fp, "ENDFUNC\n");
    fclose(fp);
    fprintf(stderr, "CPPIR fns=1 nodes=8\n");
    return 0;
}
