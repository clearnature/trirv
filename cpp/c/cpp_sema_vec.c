/* cpp_sema_vec.c —— 0.1.8：容量动态容器（D1）。
 * 只增不减；增长发生在 build/check 阶段，lower 只读。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>

void sema_ptrs_push(void ***arr, int *n, int *cap, void *item) {
    if (*n >= *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *arr = realloc(*arr, sizeof(void *) * (size_t)*cap);
        if (!*arr) abort();
    }
    (*arr)[(*n)++] = item;
}

void sema_mem_push(ClassInfo *ci, const char *name, CType *ty, int acc) {
    if (ci->nmems >= ci->mems_cap) {
        ci->mems_cap = ci->mems_cap ? ci->mems_cap * 2 : 8;
        ci->mems = realloc(ci->mems, sizeof(SemaMem) * (size_t)ci->mems_cap);
        if (!ci->mems) abort();
    }
    ci->mems[ci->nmems].name = strdup(name);
    ci->mems[ci->nmems].ty = ty;
    ci->mems[ci->nmems].acc = acc;
    ci->nmems++;
}

void sema_static_push(ClassInfo *ci, const char *name, CType *ty, int acc) {
    if (ci->nstatics >= ci->statics_cap) {
        ci->statics_cap = ci->statics_cap ? ci->statics_cap * 2 : 8;
        ci->statics = realloc(ci->statics,
                              sizeof(SemaStatic) * (size_t)ci->statics_cap);
        if (!ci->statics) abort();
    }
    ci->statics[ci->nstatics].name = strdup(name);
    ci->statics[ci->nstatics].ty = ty;
    ci->statics[ci->nstatics].acc = acc;
    ci->nstatics++;
}

void sema_vslot_push(ClassInfo *ci, const char *slot) {
    if (ci->nvslots >= ci->vslots_cap) {
        ci->vslots_cap = ci->vslots_cap ? ci->vslots_cap * 2 : 8;
        ci->vslots = realloc(ci->vslots,
                             sizeof(char *) * (size_t)ci->vslots_cap);
        if (!ci->vslots) abort();
    }
    ci->vslots[ci->nvslots++] = (char *)slot;
}
