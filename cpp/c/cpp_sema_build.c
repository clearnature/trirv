/* cpp_sema_build.c —— S1：build_classes 三 Phase + build_funcs（0.1.5）。
 * 诊断码与 Python 版恒等（E0...）；错误=stderr+exit(2)。 */
#include "cpp_sema.h"
#include "diag_kernel.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

void sema_error(const char *code, const char *msg) {
    diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_SEMA, "[SemaError] %s: %s\n", code, msg);
    exit(2);
}

void sema_init(Sema *S) {
    memset(S, 0, sizeof(*S));
    GS = S;                                /* 0.1.6 P0：rw 家族上下文就位 */
}

ClassInfo *sema_find_class(Sema *S, const char *key) {
    for (int i = 0; i < S->nclasses; i++)
        if (!strcmp(S->classes[i]->key, key)) return S->classes[i];
    return NULL;
}

static ClassInfo *classinfo_new(const char *name, const char *key) {
    ClassInfo *ci = calloc(1, sizeof(ClassInfo));
    ci->name = strdup(name);
    ci->key = strdup(key);
    return ci;
}

/* Phase A：键注册（ns 类 → ns::name） */
static void phase_a(Sema *S, Node *classes) {
    for (Node *cd = classes; cd; cd = cd->next) {
        char key[256];
        snprintf(key, sizeof(key), "%s%s%s", cd->ns ? cd->ns : "",
                 cd->ns ? "::" : "", cd->s);
        ClassInfo *prev = sema_find_class(S, key);
        if (prev) {
            if (!prev->incomplete || cd->forward)
                sema_error("E0", "类重复定义");
        }
        cd->s2 = strdup(key);                  /* key 存 s2（phase_c 用） */
        if (!prev) {
            ClassInfo *ci = classinfo_new(cd->s, key);
            ci->incomplete = cd->forward ? 1 : 0;
            sema_ptrs_push((void ***)&S->classes, &S->nclasses,
                           &S->classes_cap, ci);
        }
    }
}

const char *sema_resolve_class(Sema *S, const char *name, const char *ns) {
    char key[256];
    if (sema_find_class(S, name)) return name;
    if (ns) {
        snprintf(key, sizeof(key), "%s::%s", ns, name);
        if (sema_find_class(S, key)) return strdup(key);
    }
    if (S->cur_cls) {
        const char *k = S->cur_cls->s2 ? S->cur_cls->s2 : S->cur_cls->s;
        snprintf(key, sizeof(key), "%s::%s", k, name);
        if (sema_find_class(S, key)) return strdup(key);
    }
    {   /* 0.0.41 惰性实例化：平化名 Box__int 前缀匹配类模板 */
        const char *inst = sema_try_class_inst(S, name);
        if (inst) return inst;
    }
    return NULL;
}

/* Phase B：基类解析（键/自继承拒绝）；canon（ns 短名→键）恒等退化版
 * ——canon_stmt 完整移植=S3（ns 语料 test13 在 S3 差分验证）。 */
static void phase_b(Sema *S, Node *classes) {
    for (Node *cd = classes; cd; cd = cd->next) {
        const char *ns = cd->ns;
        const char *bkeys[S_MAX_MEMBERS]; int nb = 0;
        for (Node *b = cd->items; b; b = b->next) {
            if (b->k != NK_BASE) continue;    /* 只挑基类槽（items 混链） */
            const char *bkey = sema_resolve_class(S, b->s, ns);
            if (!bkey) sema_error("E0", "基类未定义");
            if (!strcmp(bkey, cd->s))
                sema_error("E0", "类继承自身（审计 F1）");
            /* DEF-SEMA-BASES-OVF-01（2026-12-20 #94 修后复探）：本表与 ClassInfo.bases[S_MAX_MEMBERS] 都是 64 项，
               此前按 nb++ 无上界写入——第 65 个基越界写（tricpp 崩溃、无诊断）。定长表纪律：超限硬报错。 */
            if (nb >= S_MAX_MEMBERS)
                sema_error("E0", "基类数超限（单个类最多 64 个直接基）");
            bkeys[nb++] = bkey;
        }
        ClassInfo *ci = sema_find_class(S, cd->s);
        if (ci) {
            ci->nbases = nb;
            for (int i = 0; i < nb; i++) ci->bases[i] = strdup(bkeys[i]);
            if (nb) ci->base = ci->bases[0];
            if (cd->forward) ci->incomplete = 1;
        }
        /* 2026-12-05：数据成员类型规范化（嵌套类短名 Inner → Outer::Inner、ns 内
         * 短名 → ns::K）。此前成员类型保持短名：o.in.w 类表查找失败。 */
        if (!cd->forward) {
            for (Node *m = cd->items; m; m = m->next) {
                if (m->k != NK_MEMBERDECL || !m->ty || type_kind(m->ty) != TY_STRUCT ||
                    strstr(ctype_name(m->ty), "::")) continue;
                const char *cands[2];
                int nc = 0;
                char buf[2][256];
                snprintf(buf[nc], sizeof(buf[nc]), "%s::%s",
                         cd->s2 ? cd->s2 : cd->s, ctype_name(m->ty));
                cands[nc] = buf[nc]; nc++;
                if (ns) {
                    snprintf(buf[nc], sizeof(buf[nc]), "%s::%s", ns, ctype_name(m->ty));
                    cands[nc] = buf[nc]; nc++;
                }
                for (int i = 0; i < nc; i++)
                    if (sema_find_class(S, cands[i])) {
                        m->ty = ctype_class(cands[i], ctype_is_const(m->ty));
                        break;
                    }
            }
        }
    }
}

/* Phase C：ClassInfo 成员/方法/ctor/dtor/vslots 构建（0.1.6 P0 补全） */
static void chain_append(Node **head, Node **tail, Node *n) {
    n->next = NULL;
    if (*tail) (*tail)->next = n; else *head = n;
    *tail = n;
}

/* 链表包装：ClassInfo 链不得复用 cd->items 的 next（会截断类体链——
 * 实证：methods 链尾插把 cd->items 第一项 next 清空，类体只剩一项）。
 * 浅拷贝节点=Python 同对象双列语义的 C 等价物（body/b 指针共享）。 */
static Node *link_wrap(Node *src) {
    Node *n = malloc(sizeof(Node));
    *n = *src;
    n->next = NULL;
    return n;
}

static void phase_c(Sema *S, Node *classes) {
    for (Node *cd = classes; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
        if (!ci) continue;
        ci->def_line = cd->line;
        Node *mhead = NULL, *mtail = NULL, *chead = NULL, *ctail = NULL;
        Node *dt = NULL;
        for (Node *m = cd->items; m; m = m->next) {
            if (m->k == NK_MEMBERDECL) {
                sema_mem_push(ci, m->s, m->ty, m->f1 % 4);
            } else if (m->k == NK_STATDECL) {
                sema_static_push(ci, m->s, m->ty, m->f1 % 4);
            } else if (m->k == NK_METHOD) {
                chain_append(&mhead, &mtail, link_wrap(m));
                if (m->f2 == 1 && m->s2) {          /* operator new/delete */
                    if (!strcmp(m->s2, "new")) ci->has_op_new = 1;
                    if (!strcmp(m->s2, "delete")) ci->has_op_delete = 1;
                }
            } else if (m->k == NK_CTOR) {
                chain_append(&chead, &ctail, link_wrap(m));
            } else if (m->k == NK_DTOR) {
                if (dt) sema_error("E0", "多个析构（至多一个）");
                dt = m;
            }
        }
        ci->methods = mhead;
        ci->ctors = chead;
        ci->dtor = dt;
        /* 虚槽并集：多基=位序并集（同名=E0 二义）；单基=继承副本 */
        if (ci->nbases) {
            ci->nvslots = 0;
            for (int b = 0; b < ci->nbases; b++) {
                ClassInfo *bi = sema_find_class(S, ci->bases[b]);
                if (!bi) continue;
                for (int k = 0; k < bi->nvslots; k++) {
                    const char *sl = bi->vslots[k];
                    int dup = 0;
                    for (int j = 0; j < ci->nvslots; j++)
                        if (!strcmp(ci->vslots[j], sl)) { dup = 1; break; }
                    if (dup)
                        sema_error("E0", "多基类同名虚槽（子集拒绝——二义分派）");
                    sema_vslot_push(ci, sl);
                }
            }
        } else if (ci->base) {
            ClassInfo *bi = sema_find_class(S, ci->base);
            ci->nvslots = 0;
            if (bi)
                for (int k = 0; k < bi->nvslots; k++)
                    sema_vslot_push(ci, bi->vslots[k]);
        }
        for (Node *m = ci->methods; m; m = m->next) {
            int invs = 0;
            for (int k = 0; k < ci->nvslots; k++)
                if (!strcmp(ci->vslots[k], m->s)) { invs = 1; break; }
            if (invs) m->f1 = FSET(m->f1, F_VIRTUAL);       /* 重写虚槽=隐式虚（C++ 法） */
            if ((FBIT(m->f1, F_VIRTUAL)) && !invs && !m->s2)
                sema_vslot_push(ci, m->s);
        }
        for (Node *c = ci->ctors; c; c = c->next)
            sema_check_defaults(S, c);
        for (Node *m = ci->methods; m; m = m->next)
            if (m->f2 != 1) sema_check_defaults(S, m);  /* 分配器免默认检查 */
    }
}

Sema *GS = NULL;                           /* rw 家族全局上下文（单 TU） */

void sema_build_classes(Sema *S, Node *classes) {
    /* Phase A 时把 key 存入 ClassDecl.s2（phase_c 用 key 查 info） */
    phase_a(S, classes);
    for (Node *cd = classes; cd; cd = cd->next) {
        ClassInfo *ci = sema_find_class(S, cd->s);
        if (ci) cd->s2 = ci->key;
    }
    phase_b(S, classes);
    phase_c(S, classes);
}

void sema_build_funcs(Sema *S, Node *funcs) {
    for (Node *f = funcs; f; f = f->next) {
        /* 审计 F7：签名类型未定义 → E0（诚实于声明处） */
        for (Node *p = f->items; p; p = p->next) {
            if (p->ty && type_kind(p->ty) == TY_STRUCT &&
                !sema_resolve_class(S, ctype_name(p->ty), f->ns))
                sema_error("E0", "形参类型未定义");
        }
        if (f->ty && type_kind(f->ty) == TY_STRUCT &&
            !sema_resolve_class(S, ctype_name(f->ty), f->ns))
            sema_error("E0", "返回类型未定义");
        sema_ptrs_push((void ***)&S->funcs, &S->nfuncs,
                       &S->funcs_cap, f);
    }
}
