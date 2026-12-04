/* cpp_parser_stmt2.c —— 2026-12-05 第一档：switch/break/continue 语句解析 +
 * 复合赋值算子判定。对齐 cpp_parser.py stmt() 的 switch/break/continue 分支
 * 与 OP_ASSIGN。独立成文件：cpp_parser_stmt.c 已到 300 行约定上限。
 * Switch:a=控制表达式 items=CaseArm 链；CaseArm:a=标签表达式（NULL=default）
 * items=语句链。体内直接声明由 sema 拒绝（跨 case 标签跳过初始化）。 */
#include "cpp_parser.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char *OP_ASSIGN[] = {
    "+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^=", NULL,
};

const char *p_op_assign(void) {
    PTok *t = P_peek(0);
    if (strcmp(t->kind, "PUNCT")) return NULL;
    for (int i = 0; OP_ASSIGN[i]; i++)
        if (!strcmp(t->val, OP_ASSIGN[i])) return OP_ASSIGN[i];
    return NULL;
}

static Node *p_switchstmt(PTok *t0) {
    P_expect("KW", "switch");
    P_expect("PUNCT", "(");
    Node *e = p_parse_expr();
    P_expect("PUNCT", ")");
    if (++P_blk_depth > 150) {             /* 与 p_parse_block 同一深度帽 */
        P_blk_depth--;
        parse_err(t0->line, "块嵌套过深（>150）——子集边界");
    }
    P_expect("PUNCT", "{");
    Node *sw = ast_new(NK_SWITCH, t0->line);
    sw->a = e;
    Node *tail = NULL, *cur = NULL;
    while (!P_accept("PUNCT", "}")) {
        PTok *t = P_peek(0);
        int is_case = !strcmp(t->kind, "KW") && !strcmp(t->val, "case");
        int is_dfl = !strcmp(t->kind, "KW") && !strcmp(t->val, "default");
        if (is_case || is_dfl) {
            P_next();
            Node *arm = ast_new(NK_CASEARM, t->line);
            if (is_case) {
                arm->a = p_conditional();  /* 标签表达式（sema 要求整型常量） */
                P_expect("PUNCT", ":");
            } else {
                P_expect("PUNCT", ":");
            }
            if (tail) tail->next = arm; else sw->items = arm;
            tail = arm;
            cur = arm;
            continue;
        }
        if (!cur)
            parse_err(t->line, "switch 体内首句须为 case/default 标签");
        {
            Node *st = p_parse_stmt();
            Node *stail = NULL;
            if (cur->items) {
                stail = cur->items;
                while (stail->next) stail = stail->next;
                stail->next = st;
            } else {
                cur->items = st;
            }
        }
    }
    P_blk_depth--;
    return sw;
}

Node *p_ctrl_stmt(void) {
    PTok *t = P_peek(0);
    if (!strcmp(t->val, "switch")) return p_switchstmt(t);
    P_next();
    P_expect("PUNCT", ";");
    return ast_new(!strcmp(t->val, "break") ? NK_BREAK : NK_CONT, t->line);
}
