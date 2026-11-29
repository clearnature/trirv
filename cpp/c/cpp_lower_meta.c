/* cpp_lower_meta.c —— 0.1.6 P2：类序 DFS/拷贝 ctor 判定。
 * 对齐 cpp_lower.py visit 104-117 / _ctor_is_copy 266-272。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

static const char *ckey_of(Node *cd) {
    return cd->s2 ? cd->s2 : cd->s;
}

typedef struct { Node **v; int n, cap; char **seen; int ns, scap; } Ord;

static void visit(Sema *S, Node *classes, Node *cd, Ord *o) {
    (void)S;
    const char *k = ckey_of(cd);
    for (int i = 0; i < o->ns; i++)
        if (!strcmp(o->seen[i], k)) return;
    if (o->ns < o->scap) o->seen[o->ns++] = (char *)k;
    ClassInfo *ci = sema_find_class(S, k);
    if (ci && ci->base) {
        for (Node *d = classes; d; d = d->next) {
            if (d->forward) continue;
            if (!strcmp(ckey_of(d), ci->base)) { visit(S, classes, d, o); break; }
        }
    }
    if (o->n < o->cap) o->v[o->n++] = cd;
}

Node **l_class_order(Sema *S, Node *classes, int *n_out) {
    int n = 0;
    for (Node *cd = classes; cd; cd = cd->next)
        if (!cd->forward) n++;
    Ord o;
    o.v = calloc((size_t)(n ? n : 1), sizeof(Node *));
    o.n = 0; o.cap = n;
    o.seen = calloc((size_t)(n ? n : 1), sizeof(char *));
    o.ns = 0; o.scap = n;
    for (Node *cd = classes; cd; cd = cd->next)
        if (!cd->forward) visit(S, classes, cd, &o);
    *n_out = o.n;
    return o.v;
}

int l_ctor_is_copy(Node *ctor, const char *ckey) {
    if (!ctor || ast_count(ctor->items) != 1) return 0;
    CType *pty = ctor->items->ty;
    return pty && pty->kind == TY_REF && pty->pointee &&
           pty->pointee->kind == TY_CLASS &&
           !strcmp(pty->pointee->name, ckey) &&
           pty->pointee->is_const;
}

Node *l_body_first(Node *b) {
    return (b && b->k == NK_BLOCK) ? b->items : b;
}
