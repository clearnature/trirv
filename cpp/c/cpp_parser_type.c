/* cpp_parser_type.c —— 类型解析：parse_type/_try_tspec/parse_params/
 * qual_name（0.1.4）。
 * parse_params 统一返回 N_PARAM 链（ty/s/c=默认实参 expr 或 NULL）——
 * defaults 是否存在由调用方扫链判断（0.0.11 方法默认实参面）。 */
#include "cpp_parser.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

const char *p_qual_name(const char *first) {
    /* ID (:: ID)* → "a::b"（strdup 串） */
    char *nm = strdup(first);
    while (!strcmp(P_peek(0)->kind, "PUNCT") &&
           !strcmp(P_peek(0)->val, "::")) {
        P_next();
        const char *seg = P_expect("ID", NULL)->val;
        char *n2 = malloc(strlen(nm) + 2 + strlen(seg) + 1);
        strcpy(n2, nm); strcat(n2, "::"); strcat(n2, seg);
        free(nm);
        nm = n2;
    }
    return nm;
}

CType *p_parse_type(void) {
    int is_const = P_accept("KW", "const") ? 1 : 0;
    PTok *t = P_next();
    CType *ty = NULL;
    if (!strcmp(t->kind, "KW") && !strcmp(t->val, "int"))
        ty = ctype_int(is_const);
    else if (!strcmp(t->kind, "KW") && !strcmp(t->val, "char"))
        ty = ctype_char(is_const);
    else if (!strcmp(t->kind, "KW") && !strcmp(t->val, "bool"))
        ty = ctype_bool(is_const);
    else if (!strcmp(t->kind, "KW") && !strcmp(t->val, "void"))
        ty = ctype_void();
    else if (!strcmp(t->kind, "ID")) {
        if (!strcmp(t->val, "size_t")) {
            ty = ctype_int(is_const);         /* 0.0.30 别名 */
        } else {
            const char *qn = p_qual_name(t->val);
            ty = ctype_class(qn, is_const);   /* geo::Box 限定类型 */
            if (!strcmp(P_peek(0)->kind, "PUNCT") &&
                !strcmp(P_peek(0)->val, "<")) {
                int ok = 0;
                CType *spec = p_try_tspec(ty, &ok);   /* 0.1.1 Box<int> */
                if (ok) ty = spec;
            }
        }
    } else {
        parse_err(t->line, "不支持的类型");   /* 走恢复栈（试探可回退） */
    }
    if (P_accept("PUNCT", "&"))
        ty = ctype_ref(ty);                   /* ref(ref) 构造层拒绝 */
    while (P_accept("PUNCT", "*"))
        ty = ctype_ptr(ty);
    return ty;
}

/* ID 后 <类型序列> → 平化实例类型（Box<int>→Box__int）。
 * 0.1.17：setjmp 试探退役——先 p_scan_targs 纯 token 预扫描，
 * 形态不成立则不消费；成立后真实解析（错误不再被吞）。 */
CType *p_try_tspec(CType *base, int *ok) {
    int after = 0;
    *ok = 0;
    if (!p_scan_targs(&after)) return NULL;
    P_expect("PUNCT", "<");
    CType *arr[64];
    int nargs = 0;
    for (;;) {
        CType *a = p_parse_type();
        if (nargs < 64) arr[nargs] = a;
        nargs++;
        if (!P_accept("PUNCT", ",")) break;
    }
    P_expect("PUNCT", ">");
    if (nargs > 64) return NULL;
    char flat[512] = {0};
    for (int i = 0; i < nargs; i++) {
        const char *seg = type_name(arr[i]);
        char tmp[256];
        snprintf(tmp, sizeof(tmp), "%s", seg);
        for (char *q = tmp; *q; q++) if (*q == ':') *q = '_';
        if (flat[0]) strncat(flat, "__", sizeof(flat) - strlen(flat) - 1);
        strncat(flat, tmp, sizeof(flat) - strlen(flat) - 1);
    }
    char nm[512];
    snprintf(nm, sizeof(nm), "%s__%s", ctype_name(base) ? ctype_name(base) : "", flat);
    *ok = 1;
    return ctype_class(nm, ctype_is_const(base));
}

/* ---- 0.1.17 模板实参 token 预扫描（无副作用）----
 * 只回答「当前 token 起是否构成 <类型{,类型}>」；不构造类型、不移动游标。
 * 语法面与 p_parse_type 对齐：const/unsigned 等修饰、struct tag、
 * ID[::ID]*、嵌套 <>、*、&、[dim]。`>>` 单 token=嵌套边界拒绝。 */
static int scan_angle_at(int i, int *after_gt);
static int scan_type_at(int i, int *after) {
    int n = P_n;
    if (i >= n) return 0;
    /* 限定符/内建类型修饰 */
    while (i < n && !strcmp(P_toks[i].kind, "KW") &&
           (!strcmp(P_toks[i].val, "const") || !strcmp(P_toks[i].val, "unsigned") ||
            !strcmp(P_toks[i].val, "signed") || !strcmp(P_toks[i].val, "long") ||
            !strcmp(P_toks[i].val, "short") || !strcmp(P_toks[i].val, "typename")))
        i++;
    if (i >= n) return 0;
    if (!strcmp(P_toks[i].kind, "KW") && !strcmp(P_toks[i].val, "struct")) {
        i++;
        if (i >= n) return 0;
        if (!strcmp(P_toks[i].kind, "ID")) i++;
        else return 0;
    } else if (!strcmp(P_toks[i].kind, "KW") &&
               (!strcmp(P_toks[i].val, "int") || !strcmp(P_toks[i].val, "char") ||
                !strcmp(P_toks[i].val, "void") || !strcmp(P_toks[i].val, "bool"))) {
        i++;
    } else if (!strcmp(P_toks[i].kind, "ID")) {
        i++;
        while (i + 1 < n && !strcmp(P_toks[i].kind, "PUNCT") &&
               !strcmp(P_toks[i].val, "::") &&
               !strcmp(P_toks[i + 1].kind, "ID"))
            i += 2;
        while (i < n && !strcmp(P_toks[i].kind, "PUNCT") &&
               !strcmp(P_toks[i].val, "<")) {
            int j = 0;
            if (!scan_angle_at(i, &j)) return 0;
            i = j;
        }
    } else {
        return 0;
    }
    while (i < n && !strcmp(P_toks[i].kind, "PUNCT") &&
           (!strcmp(P_toks[i].val, "*") || !strcmp(P_toks[i].val, "&")))
        i++;
    while (i < n && !strcmp(P_toks[i].kind, "PUNCT") && !strcmp(P_toks[i].val, "[")) {
        i++;
        while (i < n && strcmp(P_toks[i].val, "]")) {
            if (!strcmp(P_toks[i].kind, "PUNCT")) return 0;
            i++;
        }
        if (i >= n) return 0;
        i++;
    }
    *after = i;
    return 1;
}

/* 嵌套 <> 扫描：从任意下标 i（指向 '<'）开始，成功返回 after_gt */
static int scan_angle_at(int i, int *after_gt) {
    int n = P_n;
    if (i >= n || strcmp(P_toks[i].val, "<")) return 0;
    i++;
    for (;;) {
        int j = 0;
        if (!scan_type_at(i, &j)) return 0;
        i = j;
        if (i >= n) return 0;
        if (!strcmp(P_toks[i].kind, "PUNCT") && !strcmp(P_toks[i].val, ",")) {
            i++;
            continue;
        }
        if (!strcmp(P_toks[i].kind, "PUNCT") && !strcmp(P_toks[i].val, ">")) {
            *after_gt = i + 1;
            return 1;
        }
        return 0;
    }
}

int p_scan_targs(int *after_gt) {
    return scan_angle_at(P_i, after_gt);
}

/* params：N_PARAM 链（ty/s=name/c=默认实参|NULL），保持声明序 */
Node *p_parse_params(void) {
    Node *head = NULL, *tail = NULL;
    if (!strcmp(P_peek(0)->kind, "PUNCT") &&
        !strcmp(P_peek(0)->val, ")"))
        return NULL;
    for (;;) {
        CType *ty = p_parse_type();
        const char *nm = P_expect("ID", NULL)->val;
        Node *d = P_accept("PUNCT", "=") ? p_parse_expr() : NULL;
        Node *pn = ast_new(NK_PARAM, 0);
        pn->ty = ty; pn->s = strdup(nm); pn->c = d;
        if (tail) tail->next = pn; else head = pn;
        tail = pn;
        if (!P_accept("PUNCT", ",")) break;
    }
    return head;
}
