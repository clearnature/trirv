// clang-format off
/* be_asm_obj_view.h — SPLIT-2b 独立 lint 只读视图（非运行时 TU）。
 *
 * 仅当 cc/cg/be_asm_obj.c 脱离 cc/cc.c 的 unity include 单独编译（selfhost_std_lock A）
 * 时包含；unity 构建始终使用 cc/cc.c 中的真实定义。本文件不改变任何状态的所有权/布局，
 * 只是把 be_asm_obj 访问到的类型按当前 cc/cc.c 原样暴露给独立编译器；共享声明接口
 * 由后续 SPLIT-2c 前置设计片统一收口。 */
#ifndef TRV_BE_ASM_OBJ_VIEW_H
#define TRV_BE_ASM_OBJ_VIEW_H

#include <stdio.h>
#include <stdint.h>
#include "arena.h"
#include "type.h"
#include "wide.h"

typedef struct Node Node;
typedef struct LocVar LocVar;
typedef struct RecBlock RecBlock;
typedef struct VmtEntry VmtEntry;
typedef struct SymEnt SymEnt;
typedef struct Desg Desg;
typedef struct VolParam VolParam;
typedef struct AlignDecl AlignDecl;
typedef struct StructDef StructDef;
typedef struct SymFn SymFn;
typedef struct TReloc TReloc;
typedef struct InitStep InitStep;

#define CMPD_ARENA_BYTES 16384
#define TPOOL_CAP 15
#define CC_MAX 2
#define REC_BIAS 797161
#define REC_KIND_EMPTY 0
#define REC_KIND_LABEL 1
#define REC_KIND_RAW 2
#define REC_KIND_RAWSYM 3
#define REC_KIND_SYM 4
#define REC_KIND_INS 8
#define REC_T15 14348907LL
#define REC_T10 59049LL
#define REC_T7  2187LL
#define REC_T20 3486784401LL
#define REC_T30 205891132094649LL
#define REC_T37 450283905890997363LL
#define TY_SRC_NONE 0
#define TY_SRC_ADT  1
#define TY_SRC_TEMP 2
#define TY_SRC_NA   3
#define GROW(arr, cap, n, type) do{ \
        if((n)>=(cap)){ \
            (cap)=(cap)?(cap):8; \
            while((n)>=(cap))(cap)*=2; \
            (arr)=realloc((arr),(size_t)(cap)*sizeof(type)); \
            if(!(arr)){ fprintf(stderr,"oom\n"); exit(1); } \
        } \
    }while(0)

#ifndef TRV_TRAMPO_SLOTS
#define TRV_TRAMPO_SLOTS 5
#endif

#ifndef TRV_BE_VIEW_NO_LINK
typedef struct { char*name; int idx; } Label;
typedef struct { int **blk; int nblk; int cap; } LHash;
#define LH_SLOTS 243
#define LHP(h,i) ((h)->blk[(unsigned)(i)/LH_SLOTS]+(unsigned)(i)%LH_SLOTS)
typedef struct LinkState {
    Label *LABS;
    int NLAB;
    LHash LBL_H;
    LHash PL_H;
    Label *PLABS;
    int NPLAB;
    char **ALIAS_NAMES;
    char **ALIAS_REAL;
    int NALIAS;
    int CAPALIAS_N;
    int CAPALIAS_R;
    char **TVO_OUT;
    int NTVO;
    int CAPTVO;
    int TVO_SEQ;
    char *TVO_LINE;
    size_t CAPTVO_LINE;
    char *TVO_ST;
    int NTVO_ST;
    int CAPTVO_ST;
    int TVO_UNIT;
    const char **UNDEF_PARAMS;
    int NUNDEF_PARAMS;
    int *SYM_S;
    int *SYM_E;
    int *SYM_LBL;
    int NSYM;
    int CAPSYM;
    int *SYMRAW_S;
    int *SYMRAW_L;
    int NSYMRAW;
    int CAPSYMRAW;
    Node **REL_Q;
    int REL_N;
    int REL_CAP;
} LinkState;
extern LinkState LINK;
#endif

#ifndef TRV_BE_VIEW_NO_PG
#define PG_SLOTS 729
#define PG_MAXC 729
extern uint32_t *PG_BLK[PG_MAXC];
extern int PG_N;
#define PGW(i) (PG_BLK[(unsigned)(i)/PG_SLOTS][(unsigned)(i)%PG_SLOTS])
#endif

typedef struct {
    char *name;
    char *ty;
    Type *adt;
    int addr;
    int size;
    Node *init;
    int strinit;
    int weak;
    int align;
    unsigned char *data;
    int ext_size;
} Global;

typedef struct { int var_idx; int ndims; int stride_off[9]; } VmtVar;
typedef struct SymState {
    Arena EXT_POOL;

    Arena *CUR_EXT;
    Arena GINIT_POOL;

    VmtEntry *VMT;
    int NVMT;
    int CAPVMT;

    int LAST_TYPE_STATIC;
    int LAST_TYPE_VOLATILE;
    int LAST_TYPE_ALIGN;
    int LAST_TYPE_CONSTEXPR;
    int DEF_IS_UNION;
    int LAST_TYPE_TAGGED;
    int PT_NO_ARRAY;

    char *ALGN;
    int NALGN;
    SymEnt *SE;
    int NSE;
    int CAPSE;
    int *SCOPE;
    int NSCOPE;
    int CAPSCOPE;
    int TAG_SEQ;
    int PDEPTH;
    int EDEPTH;
    int GDEPTH;

    Desg *DESG;
    int NDESG;
    int CAPDESG;
    Type *INIT_TY_ADT;
    int DECL_KEEP_SEMI;
    VolParam *VOLP;
    int NVOLP;
    int CAPVOLP;
    int VOLP_PEAK;
    int TOP_VOLATILE;
    int MEMB_VOLATILE;
    int PARAM_VOL;
    AlignDecl *ALND;
    int NALND;
    int CAPALND;
    int ALND_PEAK;


    const char *CUR_FN_RET;
    Type *CUR_FN_RET_ADT;
    const char *CUR_FN_NAME;

    StructDef *STRUCTS;
    int NSTRUCT;
    int CAPSTRUCT;

    Type **TYPE_STRUCT_CACHE;
    int TYPE_STRUCT_CAP;
    SymFn *FNS;
    int NFN;
    int CAPFN;
    char **PROTOS;
    int NPROT;
    int CAPPROT;
    int *PROTNP;
    char **PROTRETS;
    Type **PROTRET_ADT;
    int *PROTVAR;
    int CAPPRET;
    int *PROTSTATIC;
    char ***PROTPT;
    Type ***PROTPT_ADT;
    Global *GLOBS;
    int NGLOB;
    int CAPGLOB;

    Global *HGLOB;
    int NHGLOB;
    int CAPHGLOB;

    int *DEFER_FNS;
    int NDEFER;
    int CAPDEFER;
    char **WEAKG_NAMES;
    int NWEAKG;
    int CAPWEAKG;
    const char *current_glob_name;
    int SVAL_STRSYM;
    int SVAL_STRADDR;
    TReloc *RELOC;
    int NRELOC;
    int CAPRELOC;
    const char *RELOC_CUR;
    unsigned char *RELOC_BASE;
    InitStep *ISTEPS;
    int NISTEP;
    int CAPISTEP;
    int IEXPAND_DEPTH;
    int ICONSUME_DEPTH;

    int STATIC_SEQ;
} SymState;

typedef struct CgState {

    long long **REC_SLABS;
    int NREC_SLABS;
    int CAPREC_SLABS;

    long long **RECF_SLABS;
    int NRECF_SLABS;
    int NREC;

    RecBlock *BLOCKS;
    int NBLOCKS;
    int CAPBLOCKS;

    RecBlock *FBLOCKS;
    int NFBLOCKS;

    int IS_TRVO;
    int TSRC_CUR;
    int CUR_FRAME;
    int FSPILL_OFF;
    int HIR_FREED;
    int CUR_LOWER_FN;
    int HIR_CALL_DEPTH;
    int **LBL_SEQ_FN;
    int **LBL_SEQ_ATOM;
    int NLBL_SEQ;
    int CAPLBL_SEQ;

    char **PEND_UNDEF_NAME;
    char **PEND_UNDEF_FN;
    int NPEND_UNDEF;
    int CAPPEND_UNDEF;
    char **RAW_TXT;
    int NRAW;
    int CAPRAW;
    int REC_LIMIT;
    unsigned char **ATOM_NAME;
    int NATOM;
    int CAPATOM;
    char **ATOM_TXT;
    int ATOM_TXT_N;
    int ATOM_TXT_CAP;
    int ATOM_TXT_POS;
    int **ATOM_H;
    int ATOM_CAP;
    int LBL;
    LocVar *LOC;
    int NLOC;
    int CAPLOC;
    VmtVar VMTV[64];
    int NVMTV;

    int VLA_MARK[256];
    LocVar **BLKMARK;
    int NBLK;
    int CAPBLKM;
    char CMPD_ARENA[CMPD_ARENA_BYTES];
    int CMPD_USED;
    int *LOOPBLK;

    int *SCOPE_PARENT;
    int NSCOPE;
    int CAPSCOPE;
    int CUR_SCOPE;
    int USEDREG[32];
    char **FNRETS;
    int *FNVARGS;
    char **FNEYS;
    Type **FNRET_ADT;
    int NFNRET;
    int CAPFNRET;
    int CAPFNVARGS;
    int CAPFNEYS;
    char **STRSEG;
    int *STRLEN;
    int NSTR;
    int CAPSTR;
    int CAPSTRLEN;
    int STRBASE;

    char **OCC_TXT;
    int *OCC_LEN;
    int *OCC_K;
    int NOCC;
    int CAPOCC;

    int GLOB_END;
    int IMPORT_STR_BYTES;
    int STRSEG_START;

    char **TVO_GNAME;
    char **TVO_GHEX;
    int NTG;
    int CAPTGN;
    int CAPTGH;
    const char *CURFN;
    char **LOOPEND;
    char **LOOPCONT;
    int NLOOP;
    int CAPLOOP;
    int CAPLOOPC;
    int CAPLOOPB;
    char *FUNC_EPILOGUE;

    int PP_POOL[8];
    int reg_pool_n;
    int PP_SAVED;
    int TPOOL[TPOOL_CAP];
    int TN;
    int TDN;
    int FDN;
    int CSAVE_OFF;
    int ARG_OFF;
    int ARG_SZ;
    int NFIXED;
    int A0_DIRECT;

    int FUNC_SRET;
    int FUNC_SRET_LOC;
    int TY_ANNOT;
    int FUNC_RET_BYTES;
    Type *FUNC_RET_ADT;
    int SRET_BASE;
    int FUNC_RET_BITW;
    int FUNC_RET_BITS;
    int FUNC_RET_BOOL;
    tri_wide CC_V[CC_MAX];
    int CC_R[CC_MAX];
    int CC_N;

    char GOTOL[64][64];
    int NGOTOL;
    char GOTOG[64][64];
    int NGOTOG;
    int INIT_TDN_BASE;
} CgState;

extern CgState CG;
extern SymState SYM;

/* 独立编译用跨片段/跨模块只读声明（unity 分支不包含本视图，互不影响） */
extern int HIR_STR_BASE;

#ifdef TRV_BE_VIEW_PROTOS_COMMON
extern int atom_hash_clear(void);
extern int atom_intern(const char*s);
extern const char* atom_name(int id);
extern Global *global_find(const char*s);
extern int find_label(const char*n);
extern int prev_label(const char*n);
extern void add_label(const char*n,int idx);
extern void asm_undef(const char*lab);
extern uint32_t asm_line(const char*line,int idx);
extern int labels_settled(void);
extern int rec_a(long long r);
extern int rec_b(long long r);
extern int rec_b0(long long r);
extern int rec_c(long long r);
extern long long rec_getv(int i);
extern int rec_kind(long long r);
extern void rec_text(long long r,char*buf,int cap);
extern int rec_is_load(const char*n);
extern int rec_is_store(const char*n);
#endif

#ifdef TRV_BE_VIEW_PROTOS_WRITE
extern int find_label(const char*n);
extern int prev_label(const char*n);
extern void add_label(const char*n,int idx);
extern void asm_undef(const char*lab);
extern uint32_t asm_line(const char*line,int idx);
extern const char*alias_follow(const char*n);
extern int labels_settled(void);
extern void lh_build(LHash*h,int t,int n);
extern int lh_get(LHash*h,int t,const char*n);
extern void lh_put(LHash*h,int t,int i);
extern Label *lt_at(int t,int i);
extern int sym_emit(uint32_t*prog,int idx,int rd,long long v);
extern int sym_emit_seg(uint32_t*prog,int idx,int rd,long long n);
extern int sym_parse(const char*line,char*sym,int symcap,long long*val,int*rd);
extern int sym_parse_lbl(const char*line,char*sym,int symcap,long long*val,int*rd,int*is_lbl);
extern int asm_txt_count(const char*s,int idx,int add);
extern uint32_t rec_encode(long long r,int idx);
extern int rec_is_jump(const InstDef*d);
extern void rlx_decide_pass(void);
extern int pg_alloc(int cap);
extern void pg_zero(void);
extern void pg_putn(int idx,const uint32_t*w,int used);
extern int rec_a(long long r);
extern int rec_b(long long r);
extern int rec_b0(long long r);
extern int rec_c(long long r);
extern long long rec_getv(int i);
extern int rec_kind(long long r);
extern void rec_text(long long r,char*buf,int cap);
extern int rec_is_load(const char*n);
extern int rec_is_store(const char*n);
extern int rec_label_slot(int atomid,int allow_prev);
extern Global *global_find(const char*s);
extern const char* atom_name(int id);
extern void atom_hash_clear(void);
extern void rec_view_drop_step(int*s,int*n);
#endif

#endif /* TRV_BE_ASM_OBJ_VIEW_H */
// clang-format on
