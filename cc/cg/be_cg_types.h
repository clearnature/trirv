// clang-format off
/* be_cg_types.h — SPLIT-CC SPLIT-2c 2c-0：代码生成类型与常量宏（原 cc/cc.c:5972–6164 + REC/TY/PG/TRAMPO 宏）。
 * 原位 include（cc.c:5972）以保持匿名 typedef 序号/解析序不变；CG 实例仍留 cc.c。 */
#ifndef TRV_BE_CG_TYPES_H
#define TRV_BE_CG_TYPES_H
#include "be_shared.h"

/* ===================== 寄存器式代码生成 =====================
 * 核心：局部标量变量静态分配到物理寄存器；表达式值在寄存器间传递。
 * 与栈式编译器（cc.py）的本质区别：不产生 SW/LW/ADDI sp 的压栈弹栈。
 */
typedef struct { char*name; int reg; int spilled; int off; char*ty;
                 Type *adt; int scope; int is_static; Global*g;
                 int is_vla; int vla_ndims; int vla_elem;
                 int is_vmt; int vmt_elem; int vmt_stride_off; } LocVar;

typedef struct { int var_idx; int ndims; int stride_off[9]; } VmtVar;
#define CMPD_ARENA_BYTES 16384
#define TPOOL_CAP 15
#define CC_MAX 2
/* U2：freg 虚拟号空间。整数 TPOOL 物理号 0..31 与 freg 虚拟号 64..95 严格隔离；
 * 定义提前到此处，使 in_tpool（表达式可写性判据）与 gen_func（F 搬运槽帧布局）
 * 与下游 emit_*_v 包装共用同一常量——不为绕过顺序而复制第二套数字。 */
#define TRV_FVAL_BASE 64
#define TRV_FVAL_CAP  8
/* W4.1b：atom 哈希/名字表与标签序表固定块视图（块长 3^6 = 729 槽），
 * 避免倍增的整块 realloc/malloc 卡在降低点之后的碎洞两侧。 */
#define ATOM_BLK_SLOTS    729
#define LBLSEQ_BLK_SLOTS  729
/* W4.1c-2/3：atom 名字符块池（8192 tryte/块）与 3-tryte base-243 偏移索引
 * （243^3-1 = 14,348,906；超限硬报错，不静默截断）。 */
#define ATOM_TXT_BLK      8192
#define ATOM_REF_MAX      14348906
/* ---- 模块状态 CG（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 CG.<成员>（不写 CX.xxx->）。 */
typedef struct { long long *recs; int nrec; int frame; int isfn; } RecBlock;   /* M3-04：函数级记录块；
    frame（M3-3c）= 本函数帧大小（tryte），封块时从 gen_func 带出；0 = 未知/不适用（_start 等合成块）。
    层 2 校验「s0 相对访问落在帧内」需要它，接口签名因此不变（定案 (a)）。
    isfn（A15）= 「这个块是不是函数块」——**阶段判据的唯一可靠来源**。理由：`rec_block_end_keep` 封的
    函数块会被 `rec_block_append_fblocks` 整结构拷进 BLOCKS，平移之后「所在表」这条判据就废了；而
    `frame` 不能当判据（函数块「帧大小未算出」与普通块「本来无栈帧」都是 0，H-9 明令不许拿 0 当违规）。
    所以额外记一个 bit：0 = 普通块（`rec_block_end`：_start / TRVO 导入体 / 全局数据块），1 = 函数块。 */

typedef struct CgState {
    /* M3-02：定长指令记录缓冲（一字 9 tryte）取代汇编文本行池 + 指针数组。
     * 记录只存进程内 atom/raw 编号，不写入 .trv/.trvo；见 rec_* 层。 */
    long long **REC_SLABS;
    int NREC_SLABS;
    int CAPREC_SLABS;
    /* P2（2026-12-15 用户裁决）：RECF 去单块——拼接后的整程序记录值数组改 slab 视图。
     * 第 i 条在 RECF_SLABS[i/REC_SLAB][i%REC_SLAB]；唯一访问入口 rec_getv / rec_setv。 */
    long long **RECF_SLABS;
    int NRECF_SLABS;
    int NREC;
    /* M3-04：函数级记录块（按发射/FNS 顺序拼接；deferred 函数可后填） */
    RecBlock *BLOCKS;
    int NBLOCKS;
    int CAPBLOCKS;
    /* M3-04-δ：函数块按 FNS 下标存放（deferred 后填；拼接时按 FNS 序） */
    RecBlock *FBLOCKS;
    int NFBLOCKS;
    /* M3-04-δ：流式下降状态 */
    int IS_TRVO;            /* argv[2] 后缀在 parse 前判定（undef 检查开关） */
    int TSRC_CUR;           /* M3-3c：当前发射点的类型来源标记（eval 进出时压栈式保存） */
    int CUR_FRAME;          /* M3-3c：gen_func 算出的本函数帧大小（封块时写进 RecBlock.frame） */
    int FSPILL_OFF;         /* U2：F 算术 raw↔freg 搬运槽基址（相对 s0）；-1 = 本函数无 F 算术、不占帧 */
    int HIR_FREED;          /* A15：记录已整体归还（cg_out_release）= 阶段 S3。单调置位、不复位：
                               释放之后 NREC/BLOCKS/RECF 全为 0，与「还没开始编」的 S0 同形，
                               只能靠这个标记区分——否则 S3 会被误读成 S0（对已释放对象跑校验）。 */
    int CUR_LOWER_FN;       /* 当前下降函数 FNS 下标（-1=不在函数下降） */
    int HIR_CALL_DEPTH;     /* F3-a-17 CALL-POS：H_CALL 发射期的嵌套深度（镜像 NodeCallExt.argblk） */
    int **LBL_SEQ_FN;       /* newlbl 创建序：函数下标（W4.1b 固定块视图） */
    int **LBL_SEQ_ATOM;     /* newlbl 创建序：atom id（W4.1b 固定块视图） */
    int NLBL_SEQ;
    int CAPLBL_SEQ;
    /* M3-04-δ：流式下降期未定义引用（tvo_import 后统一核验） */
    char **PEND_UNDEF_NAME;
    char **PEND_UNDEF_FN;
    int NPEND_UNDEF;
    int CAPPEND_UNDEF;
    char **RAW_TXT;       /* RAW/RAW_SYM 行原文（按 raw id） */
    int NRAW;
    int CAPRAW;
    int REC_LIMIT;        /* 记录数硬上限（0=首次使用时取 env TRV_REC_MAX 或默认 4,000,000） */
    unsigned char **ATOM_NAME; /* 名字 -> atom name 池偏移（W4.1c-2/3：3-tryte base-243 索引块视图；729 槽/块） */
    int NATOM;
    int CAPATOM;
    char **ATOM_TXT;      /* W4.1c-3：atom 名字符块池（ATOM_TXT_BLK 字符/块） */
    int ATOM_TXT_N;
    int ATOM_TXT_CAP;
    int ATOM_TXT_POS;
    int **ATOM_H;         /* 哈希槽表（W4.1b 固定块视图） */
    int ATOM_CAP;
    int LBL;
    LocVar *LOC;
    int NLOC;
    int CAPLOC;   /* 动态：单函数局部数不设上限 */
    VmtVar VMTV[64];
    int NVMTV;
    /* scope → VLA 栈顶标记槽。存 LOC 下标而非指针（2026-12-05 根修）：LOC 按
     * 8/16/32… 倍增 realloc，collect_decls 期间后续局部变量会令先前存下的
     * LocVar* 悬空 → 读已释放内存，输出非确定（4 个 VLA 兄弟块即稳定复现：
     * "load_imm: multi-segment into SCRATCH" / 指令数随机）。-1=该 scope 无 VLA。 */
    int VLA_MARK[256];
    LocVar **BLKMARK;
    int NBLK;
    int CAPBLKM;   /* 活跃块标记栈（break/continue 回退用；动态） */
    char CMPD_ARENA[CMPD_ARENA_BYTES];
    int CMPD_USED;   /* 复合赋值地址槽的名字区（每函数重置） */
    int *LOOPBLK;   /* 各层循环/switch 入口的块栈深度（动态） */
    /* 0.1.20 块作用域：scope 树 + 当前节点。scope 0=函数根，1=形参，
     * 2=函数体块，其后每个 N_BLOCK/N_FOR/N_SWITCH 一个子节点。
     * 名字解析 = 沿当前节点父链可见的 LocVar（后声明者优先）。 */
    int *SCOPE_PARENT;
    int NSCOPE;
    int CAPSCOPE;
    int CUR_SCOPE;
    int USEDREG[32];   /* 当前函数占用的寄存器 */
    char **FNRETS;
    int *FNVARGS;
    char **FNEYS;
    Type **FNRET_ADT;   /* M2-3a B2：与 FNRETS 平行，返回类型的语义类型（返回函数指针时带签名）；多数为空 */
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
    /* M3-04-β：函数体字符串 occurrence（按 FNS 顺序；OCC_K 在 strings_layout 时定） */
    char **OCC_TXT;
    int *OCC_LEN;
    int *OCC_K;
    int NOCC;
    int CAPOCC;
    /* 0.1.16：导入单元字符串已在 STRSEG 前缀占位；主单元字符串地址必须从
     * 「全局区末尾 + 导入串字节数」起算，否则全局指针初值整体偏低（KEYWORDS
     * 表指针偏 30 字节 → 词法表全错）。STRSEG_START 仍是全局区末尾。 */
    int GLOB_END;
    int IMPORT_STR_BYTES;
    int STRSEG_START;   /* 字符串段写出的起始地址（= 分配前的 STRBASE） */
    /* TRVO GLOB 初值回填表（tvo_import 收集，gen_glob_data 末尾按名回填 data） */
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
    int CAPLOOPB;   /* CAPLOOPB：LOOPBLK 容量 */
    char *FUNC_EPILOGUE;   /* 当前函数的 epilogue 标签（return 跳这里统一恢复帧） */
    /* 持久化寄存器池
     * ---------------
     * 有调用的函数只能用 callee-saved 的 s1,s2..s6——被调者不会破坏它们，
     * 代价是进函数要存、出函数要恢复（每个变量 2 条）。
     * 但"叶子函数"（函数体内没有任何调用，含 syscall）根本没人会踩它的寄存器，
     * 于是可以直接用 caller-saved 的 a 系列，一个字节的保存/恢复都不用付。
     * 池从 a_nparams 开始，避开形参占用的 a0..a(n-1)，装载时不会互相覆盖。
     * 只避开 t0-t5(表达式临时)、t6(变参块基址)、s0(帧指针)、sp/ra/zero。 */
    int PP_POOL[8];
    int reg_pool_n;
    int PP_SAVED;   /* PP_SAVED: 池里的寄存器是否需要存/恢复 */
    int TPOOL[TPOOL_CAP];   /* t0 t1 t2 t3 t4 t5 s11 + 空闲 a0-a7 */
    int TN;   /* 当前函数可用临时槽数 */
    int TDN;   /* 已占用的临时深度 */
    int FDN;   /* B3-3b：freg 值域已分配深度（虚拟号 64..95，池 0..7） */
    int CSAVE_OFF;
    int ARG_OFF;   /* 跨调用保存区 / 实参暂存区基址 */
    int ARG_SZ;   /* 每个嵌套深度实参块字节数（gen_func 设） */
    int NFIXED;   /* 当前函数固定参数个数（va_start 用） */
    int A0_DIRECT;   /* 调用结果就要留在 a0，别再拷回临时（return f() 用） */
    /* sret（struct 按值返回）状态：当前函数是否 sret、隐藏返回缓冲指针存在哪个局部槽、
     * 返回结构体多大；以及本帧里 sret 调用点缓冲区的基址。 */
    int FUNC_SRET;
    int FUNC_SRET_LOC;
    int CX_SCRATCH_DEPTH;   /* M6 尾单：复数值上下文嵌套深度（单槽草稿——嵌套即拒） */
    int TY_ANNOT;       /* B6：代码生成期记忆化窗口（gen_stmt 期间置位） */
    int FUNC_RET_BYTES;
    Type *FUNC_RET_ADT;  /* B4-e：当前函数返回语义类型（return 整浮转换判据） */
    int SRET_BASE;
    int FUNC_RET_BITW;
    int FUNC_RET_BITS;   /* 当前函数返回类型是 _BitInt(N) 时的宽度/符号性 */
    int FUNC_RET_BOOL;   /* 当前函数返回类型是 _Bool：return 的值归一到 0/1 */
    tri_wide CC_V[CC_MAX];
    int CC_R[CC_MAX];
    int CC_N;   /* 45-trit 常量超 long long */
    /* 0.1.1a C2：goto/label 编译期校验（回审——未定义标签 JAL zero
     * 曾跳进未知指令区挂死 halted=False；tri-tcc 一直拒绝） */
    char GOTOL[64][64];
    int NGOTOL;
    char GOTOG[64][64];
    int NGOTOG;
    int INIT_TDN_BASE;        /* 初始化式临时寄存器水位基线（原文件级 static，S3 漏网归 CG；C5-2） */
} CgState;

#define REC_SLAB 729   /* G-ALLOC-CLIFF（F3-a-15）：视图 slab 请求 729×9+18=6,579；旧 2187×9+18=19,701 差 18 撞 19,683 空洞 */
#define REC_BIAS 797161
#define REC_KIND_EMPTY 0
#define REC_KIND_LABEL 1
#define REC_KIND_RAW 2
#define REC_KIND_RAWSYM 3
#define REC_KIND_SYM 4
#define REC_KIND_INS 8
#define REC_T15 14348907LL          /* 3^15 */
#define REC_T10 59049LL             /* 3^10 */
#define REC_T7  2187LL              /* 3^7  */
#define REC_T20 3486784401LL        /* 3^20 */
#define REC_T30 205891132094649LL   /* 3^30 */
#define REC_T37 450283905890997363LL /* 3^37：type_src 字段基址（占 trit 37..38 两个 trit） */
/* M3-3c：每条记录携带「类型来源」标记，四值。语义来源 = m3-pipeline.md「四值标记」表：
 * NONE 未设置（层 1 拒）/ ADT 有语义类型且入侧表 / TEMP 编译器合成节点 / NA 不适用
 * （帧管理、控制流、_start、TRVO 导入体、emitf 回退）。打包时由发射方设置，
 * rec_encode 是消费方，不在那里补。 */
#define TY_SRC_NONE 0
#define TY_SRC_ADT  1
#define TY_SRC_TEMP 2
#define TY_SRC_NA   3

#define PG_SLOTS 729
#define PG_MAXC 729
#define PGW(i) (PG_BLK[(unsigned)(i)/PG_SLOTS][(unsigned)(i)%PG_SLOTS])

#define TRV_TRAMPO_SLOTS 5

#endif /* TRV_BE_CG_TYPES_H */
// clang-format on
