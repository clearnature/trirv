// clang-format off
/* be_cg_state.c — SPLIT-CC SPLIT-2c 2c-1：CG 状态实例与全局布局段（原 cc/cc.c:5592–5733 逐字迁出）。
 * 原位置单次 include（cc.c:5592）；与 be_shared/be_cg_types 共享声明（不引入 be_link_types：
 * 其匿名 typedef 提前会改 __anonN 序号，必须留在 be_asm.c 原位），
 * static CG 与 6 个布局函数保持 unity 静态可见性/解析序。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "be_shared.h"
#include "be_cg_types.h"
#ifdef TRV_BE_ASM_OBJ_UNITY
#else
#define TRV_BE_VIEW_NO_CG 1
#define TRV_BE_VIEW_NO_LINK 1
#define TRV_BE_VIEW_PROTOS_STATE 1
#include "be_standalone.h"
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
static CgState CG;          /* 零初始化；非零默认值见 cx_init() */

static VmtVar *vmt_var_of(LocVar*v){
    for(int i=0;i<CG.NVMTV;i++) if(CG.VMTV[i].var_idx>=0&&CG.VMTV[i].var_idx<CG.NLOC
                              && &CG.LOC[CG.VMTV[i].var_idx]==v) return &CG.VMTV[i];
    return NULL;
}
#define CMPD_MAX_SITES 1020                            /* ≈ 16384/16：每函数站点上限 */
/* 栈基址（tryte）：VM sp 初值（PyVM regs[2]=C VM reg[2]，一致）。
 * 内存映射：数据 200..STACK_BASE-1（全局+字符串），栈 STACK_BASE+ 向上。
 * 契约文档 trirv-unified-memory-abi.md §3；编译器链接期静态检查越界拒绝。 */
/* 0.1.16：自举数据面 >16K（cpp 全量 54K）；栈 64K→堆 512K
 * （22+ TRVO 全局+字符串累积 ~4.5K——原 4096 是小程序时代约束） */
#define TRI_STACK_BASE 262144
static void assign_glob_addrs(void);     /* 全局地址分配（会改写 STRBASE），实现见下方 */
static void gen_glob_data(void);         /* 全局数据生成（依赖字符串地址），实现见下方 */
static void reloc_resolve(int after_asm); /* 地址初值回填（重定位）；汇编之后再跑一遍回填函数地址 */

/* ===================== 全局变量（续）：文件作用域复合字面量下降 ===================== */
/* DEF-GLOB-CL-01（2026-12-11，用户裁决「真落地」）：
 * C23 6.5.2.5p5（自 C99 6.5.2.5p5 起未变）——文件作用域的复合字面量具有**静态存储期**。因此
 *   `struct S *p = &(struct S){1,2};` 不能像块作用域那样用帧内 sret 缓冲（那里没有帧），
 *   必须在全局区建一个匿名对象，再让 p 的地址初值记一条指向它的重定位。
 * 下降发生在地址分配之前、TRVO 导入与 static 提升之后：匿名对象因此和真全局一起布局，
 * `reloc_resolve(0)` 会照常回填它的实际地址，跨单元导出也走既有 GLOB/RELOC 通路。
 * 按值形态 `struct S g=(struct S){1,2};` 不需要匿名对象，由 init_encode 直接剥开。 */
static Node *gcl_lower_walk(Node *n){
    if(!n) return n;
    /* 取址形态优先：&(T){...} 整棵换成一个指向匿名全局的 N_VAR；
       不再下钻此处的 CL——它的初始化列表已经归匿名对象，随后按全局逐条走。 */
    if((n->k==N_ADDR || (n->k==N_UN && n->s && !strcmp(n->s,"&")))
       && n->e && n->e->k==N_COMPOUND){
        Type *ct=expr_type_adt(n->e);
        int sz=ct?(int)type_size(ct):0;
        if(ct && sz>0){
            char nm[64];
            for(;;){ snprintf(nm,sizeof(nm),"__gcl_%d",gcl_anon_seq++);
                     if(!global_find(nm)) break; }
            char *ts=ty_print(ct);                    /* 走打印驻点：bridge 棘轮保持 0 */
            (void)global_add(nm,ts?ts:"int",sz,n->e->e,ct);  /* global_add 自己 strdup 名字与类型串 */
            free(ts);
            Node *v=nnew(N_VAR); v->s=strdup(nm);
            gcl_lowered++;
            return v;
        }
    }
    if(n->k==N_COMPOUND) gcl_lowered++;              /* 按值形态：只计数，展开在 init_encode */
    n->l=gcl_lower_walk(n->l); n->r=gcl_lower_walk(n->r); n->e=gcl_lower_walk(n->e);
    n->cond=gcl_lower_walk(n->cond); n->then=gcl_lower_walk(n->then); n->els=gcl_lower_walk(n->els);
    n->init=gcl_lower_walk(n->init); n->step=gcl_lower_walk(n->step); n->expr=gcl_lower_walk(n->expr);
    n->stmt=gcl_lower_walk(n->stmt);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) n->lx->items[i]=gcl_lower_walk(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) n->cx->args[i]=gcl_lower_walk(n->cx->args[i]);
    if(n->dx && n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) n->dx->dinit[i]=gcl_lower_walk(n->dx->dinit[i]);
    return n;
}
static void gcl_lower_globals(void){
    /* 循环上界用动态 NGLOB：匿名对象自己的初值里还可能嵌 &(T){...}，下一轮会继续下降。 */
    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=gcl_lower_walk(SYM.GLOBS[i].init);
}

/* ===================== 全局变量（续）：地址分配与数据生成 ===================== */
static void assign_glob_addrs(void){
    int pos=GBASE;
    for(int i=0;i<SYM.NGLOB;i++){
        Global*g=&SYM.GLOBS[i];
        if(amp_reserved(g->name)){       /* T11 AMP 共享窗：地址已定，不占全局区 */
            g->size=(int)type_size(g->adt);   /* C2-c */
            if(g->size>AMP_SHARED_SZ){
                fprintf(stderr,"UNSUPPORTED: __amp_shared 超过 %d tryte 共享窗（声明 %d）\n",AMP_SHARED_SZ,g->size);
                exit(2);
            }
            continue;
        }
        /* C11 _Alignas（2026-12-05）：生效对齐 = align_effective(自然, align)；不弱于 8
         * 的请求取 lcm（_Alignas(16) int → 16 = lcm(8,16)），char _Alignas(8) → 8。
         * 无 _Alignas 的对象保持原 8 对齐——既有全局布局逐字节不变。 */
        int galn=8;
        if(g->align) galn=align_effective(g->name,g->align,ty_align_of(g->adt),0);   /* C3 */
        g->addr=((pos+galn-1)/galn)*galn;
        g->size=g->ext_size>0?g->ext_size:(int)type_size(g->adt);   /* C2-c */
        pos=g->addr+g->size;
    }
    CG.GLOB_END = pos;                       /* 全局区末尾（字符串段实际起点） */
    CG.STRBASE = pos + CG.IMPORT_STR_BYTES;     /* 主单元字符串接在导入串之后 */
}

static void gen_glob_data(void){
    for(int i=0;i<SYM.NGLOB;i++){
        Global*g=&SYM.GLOBS[i];
        SYM.current_glob_name=g->name;
        global_init_data(g->adt,g->init,&g->data,g->size,&g->strinit);   /* C2-e1 */
        if(g->strinit){                   /* 指针初始化为字符串字面量 */
            Node*strnode=g->init;
            enc_word(strnode->straddr,g->data,8);
        }
    }
    /* TRVO 导入的 GLOB 初值回填（hex → data；tvo_import 收集） */
    for(int i=0;i<CG.NTG;i++){
        for(int j=0;j<SYM.NGLOB;j++){
            if(strcmp(SYM.GLOBS[j].name,CG.TVO_GNAME[i])) continue;
            Global*g=&SYM.GLOBS[j];
            const char*h=CG.TVO_GHEX[i];
            for(int b=0;b<g->size&&h[b*2]&&h[b*2+1];b++){
                unsigned v; sscanf(h+b*2,"%2x",&v);
                g->data[b]=(unsigned char)v;
            }
            break;
        }
    }
    /* 地址初值回填（重定位）第一遍：此时全局地址与 STRSEG_START 均已最终确定。主单元自己
       的记录重写的是同一个值；导入单元的记录把 hex 里的陈旧绝对地址换成现布局的。 */
    reloc_resolve(0);
}

/* 地址初值回填（重定位）。after_asm=0：gen_glob_data 里跑一遍——对象地址与字符串地址此时已定；
 * after_asm=1：assemble_all 之后——函数地址此刻才最终确定（窥孔优化会前移标签、导入单元的代码后拼），
 * 按标签地址回填。TRVO 导入的 RELOC 记录与本单元自己记的走同一张表（M2-3a B4）。 */
static void reloc_resolve(int after_asm){
    for(int i=0;i<SYM.NRELOC;i++){
        TReloc *r=&SYM.RELOC[i]; Global*g=global_find(r->gname);
        if(!g||!g->data) continue;
        long long a=r->addend, ta=-1;
        if(r->stridx>=0){
            if(r->stridx>=CG.NSTR){ fprintf(stderr,"link error: 重定位指向不存在的字符串 #%d（%s）\n",r->stridx,r->gname); exit(1); }
            for(int t=0;t<r->stridx;t++) a+=CG.STRLEN[t];
            a+=CG.STRSEG_START;
        } else {
            Global*t=r->gsym?global_find(r->gsym):NULL;
            if(t) ta=t->addr;
            else if(r->gsym&&is_known_fn(r->gsym)){          /* 函数地址：标签地址要等汇编结束 */
                int la=after_asm?find_label(r->gsym):-1;
                if(la<0&&!after_asm) continue;
                if(la>=0) ta=(long long)la*4;
            }
            if(ta<0){ fprintf(stderr,"link error: undefined reference to '%s'（%s 的地址初值）\n",r->gsym?r->gsym:"?",r->gname); exit(1); }
            a+=ta;
        }
        if(r->off<0||r->off+8>g->size){ fprintf(stderr,"link error: 重定位越界（%s+%d）\n",r->gname,r->off); exit(1); }
        enc_word(a,g->data+r->off,8);   /* TF40：字=8 tryte（旧 45-trit 是 9，越界根因） */
    }
}
#pragma GCC diagnostic pop
// clang-format on
