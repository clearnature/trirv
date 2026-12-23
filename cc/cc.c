/* cc.c — TriRV 优化 C 编译器（寄存器式代码生成，纯 C 实现）
 *
 * 与 cc.py（栈式、教学型）的区别：
 *   - 局部变量优先映射到物理寄存器（s1/s2-s6），不再每次 SW/LW 到栈帧槽
 *   - 表达式用寄存器传递（gen_expr 返回寄存器号），二元运算直接 OP rd,ra,rb
 *   - 纯寄存器函数无 prologue/epilogue
 *   - 常量折叠、立即数装载优化
 * 目标：消除 cc.py 中 83% 的栈搬运指令（70 条/迭代 -> ~5 条/迭代）。
 *
 * 输出 TRV1 格式（小端），现有 trirv_vm 可直接加载。
 * 用法: ./trirv_cc <src.c> <out.trv>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>

/* P1.4b：Type ADT 以 unity include 进入 trirv_cc，保持自举单 TU。
 * 生产布局逐步改走 Type ADT；字符串路径仅作迁移 shim。
 * M1 ③（2026-12-05）：TypeCtx 接 Arena——Arena 先于类型内核并入自举单元。 */
#include "arena.c"
#include "type.c"
#include "hir.c"

/* ===================== CompileCtx（M2-2/S3）=====================
 * 显式上下文：聚合各模块状态的指针，并持有持久 Arena、函数级临时 Arena、类型上下文、
 * 错误计数与诊断缓冲。模块实例是单层的——模块内部引用写 ASM.X / LEX.X / PP.X / SYM.X / CG.X / LINK.X，
 * 不经过这里；各模块状态的具体类型在各自代码段顶部定义（那里成员类型才齐），
 * 这里只需要前向声明的结构体标记。 */
struct AsmState;
struct LexState;
struct PpState;
struct SymState;
struct CgState;
struct LinkState;
typedef struct {
    struct AsmState *relax;   /* 汇编弛豫与输出格式 */
    struct LexState *lex;     /* 词法 */
    struct PpState *pp;       /* 预处理 */
    struct SymState *sym;     /* 符号与类型 */
    struct CgState *cg;       /* 代码生成 */
    struct LinkState *link;   /* 最终编码 */
    Arena *perm;              /* 持久 Arena（Node 负载等全文件存活的对象） */
    Arena *fn_tmp;            /* 函数级临时 Arena（尚未引入：恒 0） */
    TypeCtx *types;           /* 类型上下文（原 TYPE_CTX；main 里 type_ctx_new 赋值） */
    int err_cnt, err_cap;     /* 错误计数与上限：cx_errorf 计数，到上限温和中止 */
    int err_bad;              /* 本条语句/声明已出过错——其后的诊断视为级联，不再打印 */
    char *diag_buf;           /* 诊断缓冲：S4 不分配（cx_errorf 直接打印） */
} CompileCtx;
static CompileCtx CX;
static void cx_init(void);    /* 定义在 main 之前：那时各模块状态都已定义完 */

/* S4（M2-2）：统一诊断出口。消息原样打印（调用方的格式串自带 "L%d: error: " 等前缀，与此前逐一
 * fprintf 时逐字节相同）；计入 CX.err_cnt，到上限温和中止。同一条语句/声明只报第一条：出错后
 * CX.err_bad 置位，其后的诊断视为级联丢弃，由语句循环 / 顶层循环丢弃本条（没自然收尾才同步到边界）。
 * 不分配诊断缓冲，不用 setjmp。 */
static void cx_errorf(const char *fmt, ...){
    va_list ap;
    if(!CX.err_bad){
        va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap);
        if(++CX.err_cnt>=CX.err_cap){ fprintf(stderr,"trirv_cc: too many errors, stopping\n"); exit(1); }
    }
    CX.err_bad=1;
}
/* 出过诊断的编译到此为止：不进下一阶段、不留产物。前端结束（S4）与代码生成期（M2-3a B2）同一个闸门。 */
static void err_gate(void){ if(CX.err_cnt) exit(1); }

/* ===================== ISA 常量（对齐 isa.py）===================== */

/* 物理寄存器编号（3-trit 字段 0..26）*/
#define ZERO 0
#define RA   1
#define SP   2
#define GP   3
#define TP   4
#define T0   5
#define T1   6
#define T2   7
#define FP   8    /* s0 */
#define S1   9
#define A7   17
#define T3   28
#define T4   29
#define T5   30
#define T6   31
#define S2   18
#define S11  27

/* opcode */
#define O_OP 0
#define O_OPIMM 1
#define O_LOAD 2
#define O_STORE 3
#define O_BRANCH 4
#define O_JAL 5
#define O_JALR 6
#define O_LUI 7
#define O_SYSTEM 9
#define O_FENCE 10
#define O_TLOGIC 11
#define O_TLIT 22
#define O_TC 23
#define O_ZICSR 16
/* A 扩展（LRW/SCW/AMO*）：VM 与 Python 汇编器同编号 */
#define O_ATOMIC 18
#define O_MEXT 13
#define O_DIVEXT 14
#define O_REMEXT 15

/* ---- 模块状态 ASM（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 ASM.<成员>（不写 CX.xxx->）。 */
typedef struct AsmState {
    char CURASM[512];
    /* ---- ADR-16 长分支弛豫状态（批次 3.3）----
     * RELAX[i]=1 表示 OUT 行 i 是超窗条件分支，编码时展开为
     * 反条件分支(imm=2 固定槽距) + JAL zero 承担长跳（2 槽布局）。
     * RELAX_HIT=本轮有新增标记 → assemble_all 外层再迭代一轮
     * （弛豫 +1 槽移动后续标签，LABS 重建自动反映——trirv_cc 每轮重扫
     * OUT 无基线累积问题）。标记存稀疏有序表（rlx_*，2026-12-05 省堆）。 */
    int RELAX_CUR;
    int RELAX_MODE;
    int RELAX_HIT;
    /* 2026-12-05 省堆：弛豫标记改稀疏表——按 OUT 行号有序的 (行号, 标签槽) 对。原实现按
     * CAPOUT 各 calloc 一份 int 数组：自编译 CAPOUT=262144 时两份共 4.72M tryte，在汇编末尾
     * 才分配、要整块连续空间，而真正被标记的行只有几百条。语义不变：RELAX[i]=1 ⇔ 表里有
     * 行号 i，RELAX_LBLV[i] ⇔ 其标签槽。二分定位，不依赖标记出现的顺序。 */
    int *RLX_IDX;
    int *RLX_LV;
    unsigned char *RLX_TRAMPO;   /* ARCH-TRAMPO：1=该行是 JAL veneer（编码轮走 asm_veneer） */
    int NRLX;
    int CAPRLX;
    /* 最终编码轮标志（assemble_all 的编码循环置 1）。此前的坑（2026-12-05）：JAL/分支的
     * 标签操作数查不到时静默走 atoi(标签名)=0，编成「跳转到自己」——导入单元里一个没改名的
     * static 引用就这么无声通过。计数轮（prog 未分配）前向标签合法未定义，照旧容忍；最终轮里
     * 非数字的未定义标签 = 未定义引用：收集齐全后在编码轮末尾统一报出、exit 3（链接器语义）。
     * TRV_UNRESOLVED=ignore-all：显式放行（给明知只链了一部分对象的批量链接用），仍逐个打
     * 警告并写明那些调用点被编成跳转到自身。 */
    int ASM_FINAL;
    char UNDEF_LBLS[32][32];
    int NUNDEF_LBLS;   /* 首轮见到的顺序，去重 */
    /* TRV2 输出模式（.trv2/TRV_FORMAT=2）：流制窗=tryte 口径——B/TC 分支门
     * 收窄为 ±273 槽（=±1093 tryte ÷ 3~4 tryte/指令的保守界），超窗走弛豫。
     * TRV1 槽制保持 ±1093 槽（ADR-16/17 双格式口径）。 */
    int OUT_FMT_TRV2;
    int COMPACT_MODE;   /* -1=未读 env，缓存避免逐指令 getenv */
    /* 未知助记符（2026-12-10 补）：此前只打印一行后留零字，等于静默 NOP——
     * TNOT 当年就这么丢过一整批 `~`（见 ITAB 处坑实录）。现在计数并在编码轮末尾
     * 硬失败；TRV_ASM_UNKNOWN=ignore 可显式放行（给明知含外来助记符的语料用）。 */
    int NBADOP;
    char BADOP[4][40];
    /* 非法寄存器名（2026-12-10 FIX-REGNAME-01）：与未知助记符同族——非法输入不得产出脏字。
     * 此前靠 putf 的 overflow 兜底：exit(1)、只报第一条、消息是内部细节（x=-1 w=4 lo=3），
     * 调用方看不出「哪个寄存器名写错了」。现在提前拦、记账、编码轮末 rc=3 汇总。 */
    int NBADREG;
    char BADREG[4][48];
} AsmState;
static AsmState ASM;          /* 零初始化；非零默认值见 cx_init() */

static int p3(int n){ int r=1; while(n-->0) r*=3; return r; }
static const int PW[20] = {1,3,9,27,81,243,729,2187,6561,19683,59049,
    177147,531441,1594323,4782969,14348907,43046721,129140163,387420489,1162261467};

/* 字段放置：把 w 位(3进制)值 x 放到 [lo,hi]，要求该区间为 0 */
static uint32_t putf(uint32_t v,int lo,int hi,int x){
    int w=hi-lo+1, mx=p3(w);
    if(x<0 || x>=mx){ fprintf(stderr,"putf overflow x=%d w=%d lo=%d | line: %s\n",x,w,lo,ASM.CURASM); exit(1); }
    return v + (uint32_t)((uint64_t)x*(uint64_t)PW[lo]);
}
static uint32_t encR(int op,int f2,int rs2,int rs1,int funct,int rd){
    uint32_t v=0;
    v=putf(v,0,2,op); v=putf(v,3,6,rd); v=putf(v,7,8,funct);
    v=putf(v,9,12,rs1); v=putf(v,13,16,rs2); v=putf(v,17,19,f2);
    return v;
}
/* 立即数越界必须炸，不能取模。
 * 取模会生成"能跑但算错"的指令：ADDI x1,x0,5000 静默变成 626，LUI 1594323 变成 0，
 * 程序照常输出数字，只是数字是错的 —— 比编译失败危险得多（2026-11-19 定为此策略）。
 * 范围与 trirv_asm.parse_int 一致：正数是原始位模式 0..3^n-1，负数按 3 补码 -lim..-1。 */
#define IMM7_LIM   1093
static int rlx_pos(int i){                     /* 第一个行号 >= i 的表项下标 */
    int lo=0, hi=ASM.NRLX;
    while(lo<hi){ int mid=lo+(hi-lo)/2; if(ASM.RLX_IDX[mid]<i) lo=mid+1; else hi=mid; }
    return lo;
}
static int rlx_find(int i){ int p=rlx_pos(i); return (p<ASM.NRLX&&ASM.RLX_IDX[p]==i)?p:-1; }
static int rlx_mark2(int i,int lt,int trampo){ /* 返回 1 = 新增标记；已有则只刷新标签槽 */
    int p=rlx_pos(i);
    if(p<ASM.NRLX&&ASM.RLX_IDX[p]==i){ ASM.RLX_LV[p]=lt; ASM.RLX_TRAMPO[p]=(unsigned char)trampo; return 0; }
    if(ASM.NRLX>=ASM.CAPRLX){
        int nc=ASM.CAPRLX?ASM.CAPRLX*2:256; int *ni=realloc(ASM.RLX_IDX,(size_t)nc*sizeof(int));
        int *nl; unsigned char *nt;
        if(!ni){ fprintf(stderr,"trirv_cc: out of memory（弛豫表）\n"); exit(125); }
        ASM.RLX_IDX=ni;
        nl=realloc(ASM.RLX_LV,(size_t)nc*sizeof(int));
        if(!nl){ fprintf(stderr,"trirv_cc: out of memory（弛豫表）\n"); exit(125); }
        ASM.RLX_LV=nl;
        nt=realloc(ASM.RLX_TRAMPO,(size_t)nc);
        if(!nt){ fprintf(stderr,"trirv_cc: out of memory（弛豫表）\n"); exit(125); }
        ASM.RLX_TRAMPO=nt; ASM.CAPRLX=nc;
    }
    memmove(&ASM.RLX_IDX[p+1],&ASM.RLX_IDX[p],(size_t)(ASM.NRLX-p)*sizeof(int));
    memmove(&ASM.RLX_LV[p+1],&ASM.RLX_LV[p],(size_t)(ASM.NRLX-p)*sizeof(int));
    memmove(&ASM.RLX_TRAMPO[p+1],&ASM.RLX_TRAMPO[p],(size_t)(ASM.NRLX-p));
    ASM.RLX_IDX[p]=i; ASM.RLX_LV[p]=lt; ASM.RLX_TRAMPO[p]=(unsigned char)trampo; ASM.NRLX++;
    return 1;
}
static int rlx_mark(int i,int lt){ return rlx_mark2(i,lt,0); }
/* ARCH-TRAMPO：JAL veneer 槽距窗。TRV2 tryte 窗 ±797161，密度 3~4 tryte/槽 →
 * 保守槽窗 = 797161/4 = 199290（4×199290 确定装得下，更大可能越窗必跳板）。 */
#define TRV_TRAMPO_SLOTWIN 199290
static int br_window_slots(void){ return ASM.OUT_FMT_TRV2 ? 273 : IMM7_LIM; }
#define IMM13_LIM  797161
static int imm7ok(int v){
    if(v< -IMM7_LIM || v> 2186){ fprintf(stderr,"IMM7 overflow %d | line: %s\n",v,ASM.CURASM); exit(1); }
    return ((v%2187)+2187)%2187;
}
static int imm13ok(int v){
    if(v< -IMM13_LIM || v> 1594322){ fprintf(stderr,"IMM13 overflow %d | line: %s\n",v,ASM.CURASM); exit(1); }
    return ((v%1594323)+1594323)%1594323;
}
static uint32_t encI(int op,int imm7,int rs1,int funct,int rd){
    uint32_t v=0;
    v=putf(v,0,2,op); v=putf(v,3,6,rd); v=putf(v,7,8,funct);
    v=putf(v,9,12,rs1);
    int m=imm7ok(imm7);
    v=putf(v,13,19,m);
    return v;
}
static uint32_t encS(int op,int imm7,int rs2,int rs1,int funct){
    uint32_t v=0;
    v=putf(v,0,2,op); v=putf(v,7,8,funct);
    v=putf(v,9,12,rs1); v=putf(v,13,16,rs2);
    int m=imm7ok(imm7);
    v=putf(v,3,6,m%81); v=putf(v,17,19,m/81);
    return v;
}
/* ---- T10d TC 压缩发射（TRV_COMPACT=1 启用，编码期选取）----
 * 五类静态子集指令（TC v2，T10e 数据拍板）：asm_line 在全宽编码前检查
 * 压缩形态，命中即返回 15-trit TC 词（槽内仍占 4-tryte，TRV2 打包层按
 * 首 tryte 判宽裁剪到 3-tryte）；不命中回落全宽——零正确性风险。
 * 寄存器窗口与双 VM isa.C_REGS 一致：t0-t2/s0/s1/a0-a2（代码生成热点
 * 寄存器对齐——musl 语料实测原 ABI 窗口命中率仅 0.8%，本窗口下五类
 * 合计 30.4% 槽 → TRV2 打包节省 ≈7.6%）。
 * 子格式：sf0 C-ADDI rd_s,rs1_s,imm4（窗内双寄存器 ±40）；
 *         sf1/2 C-LWs/C-SWs r_s,off7（基址隐含 s0 帧指针）；
 *         sf3/4 C-BEQ/C-BNE r_s,delta7（vs zero）。
 * 编码期选取（而非文本层改写）的理由：分支步距 imm=lt-idx 只有在此处
 * 才有精确值（&sym 行展开条数定点迭代后才能定），文本层算 slot 序号
 * 必须复刻整套计数逻辑——重复实现即双份 bug 温床。 */
#define TC_FP 8                  /* 帧指针 s0 的物理寄存器号 */
static int tc_compact(void){
    if(ASM.COMPACT_MODE<0) ASM.COMPACT_MODE=getenv("TRV_COMPACT")?1:0;
    return ASM.COMPACT_MODE;
}
static int tc_reg(int r){        /* 窗口寄存器号 → 子集索引；窗口外 -1 */
    switch(r){
    case 5:return 0; case 6:return 1; case 7:return 2; case 8:return 3;
    case 9:return 4; case 10:return 5; case 11:return 6; case 12:return 7;
    }
    return -1;
}
static uint32_t enc_tc(int sf,int reg_s,int imm){
    uint32_t v=0;
    v=putf(v,0,2,O_TC);          /* opcode 23 */
    v=putf(v,3,4,sf);            /* 子格式 0-4 */
    v=putf(v,5,7,reg_s);         /* 3-trit 子集索引 */
    v=putf(v,8,14,imm7ok(imm));  /* 7-trit 立即数（帧窗/分支用全域） */
    return v;
}
/* sf5 C-J/C-JAL（ADR-03）：t5=link，t6-t14=imm9 ±9841 tryte（槽距门 ±2460） */
static uint32_t enc_tc_jump(int link,int delta9){
    uint32_t v=0;
    int im=((delta9%19683)+19683)%19683;
    v=putf(v,0,2,O_TC); v=putf(v,3,4,5);
    v=putf(v,5,5,link);
    v=putf(v,6,14,im);
    return v;
}
static uint32_t enc_tc_addi(int rd_s,int rs1_s,int imm4){
    /* sf0 双寄存器布局：t5-t7=rd_s, t8-t10=rs1_s, t11-t14=imm4（±40） */
    uint32_t v=0;
    v=putf(v,0,2,O_TC);
    v=putf(v,3,4,0);
    v=putf(v,5,7,rd_s);
    v=putf(v,8,10,rs1_s);
    v=putf(v,11,14,((imm4%81)+81)%81);
    return v;
}
static uint32_t encU(int op,int imm13,int rd){
    uint32_t v=0;
    v=putf(v,0,2,op); v=putf(v,3,6,rd);
    int m=imm13ok(imm13);
    v=putf(v,7,19,m);
    return v;
}

/* 助记符表: name -> (opcode,funct,funct2,fmt)  fmt: 0=R 1=I 2=S/B 3=U/J */
typedef struct { const char *n; int op,fu,f2,fmt; } InstDef;
static const InstDef ITAB[] = {
    {"ADD",O_OP,0,0,0},{"SUB",O_OP,0,1,0},{"SLL",O_OP,1,0,0},{"SLT",O_OP,1,1,0},
    {"SLTU",O_OP,1,2,0},{"XOR",O_OP,2,0,0},{"SRL",O_OP,2,1,0},{"SRA",O_OP,2,2,0},
    {"OR",O_OP,3,0,0},{"AND",O_OP,3,1,0},
    {"MUL",O_MEXT,0,0,0},{"MULH",O_MEXT,1,0,0},{"MULHSU",O_MEXT,2,0,0},{"MULHU",O_MEXT,3,0,0},
    {"DIV",O_DIVEXT,0,0,0},{"DIVU",O_DIVEXT,1,0,0},{"REM",O_REMEXT,0,0,0},{"REMU",O_REMEXT,1,0,0},
    {"ADDI",O_OPIMM,0,0,1},{"SLTI",O_OPIMM,1,0,1},{"SLTIU",O_OPIMM,5,0,1},
    {"XORI",O_OPIMM,2,0,1},{"ORI",O_OPIMM,3,0,1},{"ANDI",O_OPIMM,6,0,1},
    {"SLLI",O_OPIMM,4,0,1},{"SRLI",O_OPIMM,7,0,1},{"SRAI",O_OPIMM,8,0,1},
    {"LB",O_LOAD,0,0,1},{"LH",O_LOAD,1,0,1},{"LW",O_LOAD,2,0,1},
    {"LBU",O_LOAD,3,0,1},{"LHU",O_LOAD,4,0,1},{"LW4",O_LOAD,5,0,1},
    {"SB",O_STORE,0,0,2},{"SH",O_STORE,1,0,2},{"SW",O_STORE,2,0,2},{"SW4",O_STORE,3,0,2},
    {"BEQ",O_BRANCH,0,0,2},{"BNE",O_BRANCH,1,0,2},{"BLT",O_BRANCH,2,0,2},
    {"BGE",O_BRANCH,3,0,2},{"BLTU",O_BRANCH,4,0,2},{"BGEU",O_BRANCH,5,0,2},
    {"JAL",O_JAL,0,0,3},{"JALR",O_JALR,0,0,1},{"LUI",O_LUI,0,0,3},
    /* AUIPC（FIX-ISA-PORT-02a）：U 型 {8,0,0}，语义 rd = old_pc + imm*3^7
       （vm/vm.c:1939）。此前只有豁免没有表项——手写 AUIPC 被 find_inst 硬失败。
       注意它**不是** LUI 的别名：LUI 取 imm 做常数，AUIPC 加的是当前 PC。
       opcode 8 写字面量：`O_AUIPC` 属 L7 已退役宏（孤儿宏名单），不得为整齐新增宏——
       同 `TPACK/TUNPACK` 的 opcode 12 处理。 */
    {"AUIPC",8,0,0,3},
    /* A 扩展（02a）：{18,0,0}=LRW、{18,0,1}=SCW、{18,1,0..6}=AMO*（对齐
       isa/isa.py:158 与 vm/vm.c:257）。fmt=0 但**不走通用 R 型语法**：
       地址寄存器在括号里（详见 asm_line 的 O_ATOMIC 分支）。 */
    {"LRW",O_ATOMIC,0,0,0},{"SCW",O_ATOMIC,0,1,0},
    {"AMOADD",O_ATOMIC,1,0,0},{"AMOSWAP",O_ATOMIC,1,1,0},{"AMOAND",O_ATOMIC,1,2,0},
    {"AMOOR",O_ATOMIC,1,3,0},{"AMOXOR",O_ATOMIC,1,4,0},
    {"AMOMIN",O_ATOMIC,1,5,0},{"AMOMAX",O_ATOMIC,1,6,0},
    /* F 算术 + 比较（FIX-ISA-PORT-02b）：**16 个汇编名**。基名 = TF45（funct2=1），`.S` = TF20（funct2=0）。
       口径 = isa/isa.py:163-172 与 vm/vm.c:263-272，逐条对齐；
       访存/转换（FLW/FSW/FCVT）属 02c，不在本批。
       freg 是独立寄存器文件（vm/vm.c:365），操作数名由 freg_ck 校验。 */
    {"FADD",19,0,1,0},{"FSUB",19,1,1,0},{"FMUL",19,2,1,0},{"FDIV",19,3,1,0},{"FSQRT",19,4,1,0},
    {"FADD.S",19,0,0,0},{"FSUB.S",19,1,0,0},{"FMUL.S",19,2,0,0},{"FDIV.S",19,3,0,0},
    {"FSQRT.S",19,4,0,0},
    {"FEQ",21,0,1,0},{"FLT",21,1,1,0},{"FLE",21,2,1,0},
    {"FEQ.S",21,0,0,0},{"FLT.S",21,1,0,0},{"FLE.S",21,2,0,0},
    /* F 访存与转换（FIX-ISA-PORT-02c）：4 + 3。**档位编进 funct**（I/S 型的 funct2 是立即数
       的一部分，塞不进档位）：FLW 1/0（TF45/TF20）、FSW 3/2，FCVT.W 5、FCVT.F 7、FCVT.W.T 8。
       口径 = isa/isa.py:169-178 与 vm/vm.c:267-272。 */
    {"FLW",20,1,0,1},{"FLW.S",20,0,0,1},{"FSW",20,3,0,2},{"FSW.S",20,2,0,2},
    {"FCVT.W",20,5,0,0},{"FCVT.F",20,7,0,0},{"FCVT.W.T",20,8,0,0},

    /* SEQ/SNE 已删（2026-12-10 LOCK-ITAB-01）：编码 {11,funct=3,f2=0/1} 在 VM 解码表
       （vm/vm.c opcode 11 只有 funct 0/1/2）里**不存在**，属「编得出、跑不出」的死条目。
       VM 解码表是权威，ITAB 对齐它，不是反过来；需要 seq/sne 时用 SUB+SLTIU 组合，
       不新增 VM 指令。删掉后手写 SEQ 会被 find_inst 硬失败接管（rc=3、不留产物）。 */
    {"TMIN",O_TLOGIC,0,0,0},{"TMAX",O_TLOGIC,0,1,0},   /* R 型：逐 trit min/max，供位运算适配层 */
    {"TAND",O_TLOGIC,1,0,0},{"TOR",O_TLOGIC,1,1,0},
    /* TNOT {11,funct=0,funct2=2}：2026-11-22 本征方言启用。坑实录：TNOT 曾
       不在 ITAB——find_inst 返回 NULL → 行报 unknown mnemonic 后槽位留零字
       （NOP），~ 静默变成原值穿透；fmt==0 块内的特判因 d==NULL 是死代码。 */
    {"TNOT",O_TLOGIC,0,2,0},
    /* T-LOGIC 其余单操作数指令（2026-12-10 补收）：VM 早已实现、Python 汇编器也收，
       唯独 C 编译器 ITAB 漏名 → 行报 unknown mnemonic 后留零字当 NOP（静默穿透）。
       编码对齐 vm/vm.c:247-249 的 {op,funct,funct2}。 */
    {"TNEG",O_TLOGIC,1,2,0},
    {"TSEXT",O_TLOGIC,2,0,0},
    {"TPACK",12,0,0,0},{"TUNPACK",12,0,1,0},   /* opcode 12 用字面量：O_TPACK 属 L7 已退役宏，不得回潮 */
    /* T-LIT 文字运算（opcode 22，§6.1）：R 型单操作数，funct=a */
    {"LIT0",O_TLIT,0,0,0},{"LIT1",O_TLIT,1,0,0},{"LIT2",O_TLIT,2,0,0},
    {"ECALL",O_SYSTEM,0,0,1},{"FENCE.I",O_FENCE,1,0,1},
    {"CSRRW",O_ZICSR,0,0,1},{"CSRRS",O_ZICSR,1,0,1},{"CSRRC",O_ZICSR,2,0,1},
    {"CSRRWI",O_ZICSR,3,0,1},{"CSRRSI",O_ZICSR,4,0,1},{"CSRRCI",O_ZICSR,5,0,1},
    {"CSRRW.H",O_SYSTEM,2,0,1},{"CSRRS.H",O_SYSTEM,3,0,1},{"CSRRC.H",O_SYSTEM,4,0,1},
    {"CSRRWI.H",O_SYSTEM,5,0,1},{"CSRRSI.H",O_SYSTEM,6,0,1},{"CSRRCI.H",O_SYSTEM,7,0,1},
    /* TC 压缩助记符（T10d：fmt=5 标识 TC 格式——15-trit / 3-tryte 对齐） */
    {"C-ADDI",O_TC,0,0,5},{"C-LWs",O_TC,1,0,5},{"C-SWs",O_TC,2,0,5},
    {"C-BEQ",O_TC,3,0,5},{"C-BNE",O_TC,4,0,5},{"C-J",O_TC,5,0,5},{"C-JAL",O_TC,5,0,5},
    {NULL,0,0,0,0}
};
static const InstDef* find_inst(const char*n){
    for(const InstDef*p=ITAB;p->n;p++) if(!strcmp(p->n,n)) return p;
    return NULL;
}
/* 寄存器别名表 */
typedef struct { const char*n; int r; } RegDef;
static const RegDef REGTAB[] = {
    {"zero",ZERO},{"x0",0},{"ra",RA},{"sp",SP},{"gp",GP},{"tp",TP},
    {"x1",1},{"x2",2},{"x3",3},{"x4",4},   /* FIX-REGNAME-01：别名 ra/sp/gp/tp 的编号形式不能缺 */
    {"t0",T0},{"x5",5},{"t1",T1},{"x6",6},{"t2",T2},{"x7",7},
    {"s0",FP},{"fp",FP},{"x8",8},{"s1",S1},{"x9",9},
    {"a0",10},{"a1",11},{"a2",12},{"a3",13},{"a4",14},{"a5",15},{"a6",16},{"a7",17},
    {"s2",S2},{"s3",19},{"s4",20},{"s5",21},{"s6",22},
    {"s7",23},{"s8",24},{"s9",25},{"s10",26},{"s11",S11},
    {"t3",T3},{"t4",T4},{"t5",T5},{"t6",T6},
    {"x10",10},{"x11",11},{"x12",12},{"x13",13},{"x14",14},{"x15",15},{"x16",16},{"x17",17},
    {"x18",18},{"x19",19},{"x20",20},{"x21",21},{"x22",22},{"x23",23},{"x24",24},{"x25",25},
    {"x26",26},{"x27",27},{"x28",28},{"x29",29},{"x30",30},{"x31",31},
    {NULL,0}
};
static int find_reg(const char*n){
    for(const RegDef*p=REGTAB;p->n;p++) if(!strcmp(p->n,n)) return p->r;
    return -1;
}
/* 寄存器名集中校验（FIX-REGNAME-01）：编码路径一律走这里，不走裸 find_reg。
 * 非法名在 ASM_FINAL 轮记账（只记前 4 条，防刷屏），返回 -1；调用方**必须在编码前**判 <0 并返回 0，
 * 不许把 -1 递给 encR/encI —— 那会走到 putf 的 overflow（exit(1)，只报第一条、消息不可读）。
 * 与 find_inst 未命中的区别：非法寄存器名**没有** ignore 开关（放行只会产出脏字，无兼容价值）。 */
static int reg_ck(const char*n,const char*op){
    int r=find_reg(n);
    if(r<0 && ASM.ASM_FINAL){
        if(ASM.NBADREG<4) snprintf(ASM.BADREG[ASM.NBADREG],sizeof(ASM.BADREG[0]),"%s（%s）",n,op);
        ASM.NBADREG++;
    }
    return r;
}
/* `(rs1)` 形式的地址操作数（A 扩展用；与 LW/SW 的 imm(rs1) 同形但无偏移）。
 * 只接受「左括号 + 寄存器名 + 右括号 + 可有尾空格」——`(a0`、`(a0)x`、`8(a0)` 一律拒，
 * 返回 -1（不用 -1 冒充寄存器：调用方判 <0 即 return 0，不会走到 putf 的 overflow）。 */
static int asm_paren_reg(char *s,const char *op){
    while(*s==' '||*s=='\t') s++;
    if(*s!='(') return -1;
    char rr[32]; int k=0; char *q=s+1;
    while(*q&&*q!=')'&&k<31) rr[k++]=*q++;
    rr[k]=0;
    if(*q!=')') return -1;
    q++; while(*q==' '||*q=='\t') q++;
    if(*q) return -1;
    return reg_ck(rr,op);
}
/* F 寄存器表（FIX-ISA-PORT-02b-0）：**f0..f31**，与 REGTAB 同形同纪律，但**独立一张表**。
 * 理由不是洁癖：VM 里 freg 是独立的寄存器文件（vm/vm.c:365 的 freg[32]），
 * 与整数寄存器不通用。若让 `FADD x1, x2, x3` 按整数表放行，会把 1/2/3 当 f 号编出去，
 * VM 读写的是另一组寄存器——**结果错且毫无提示**，比报错危险得多。
 * 这张表先于任何 F 指令落地（02b-0），先把「寄存器面」验证干净，再接 16+7 条指令：
 * 面错了所有 F 指令一起错，指令错了只错那一条，归因顺序不能反。 */
typedef struct { const char *n; int r; } FRegDef;
static const FRegDef FRTAB[] = {
    {"f0",0},{"f1",1},{"f2",2},{"f3",3},{"f4",4},{"f5",5},{"f6",6},{"f7",7},
    {"f8",8},{"f9",9},{"f10",10},{"f11",11},{"f12",12},{"f13",13},{"f14",14},{"f15",15},
    {"f16",16},{"f17",17},{"f18",18},{"f19",19},{"f20",20},{"f21",21},{"f22",22},{"f23",23},
    {"f24",24},{"f25",25},{"f26",26},{"f27",27},{"f28",28},{"f29",29},{"f30",30},{"f31",31},
    {NULL,0}
};
static int find_freg(const char*n){
    for(const FRegDef*p=FRTAB;p->n;p++) if(!strcmp(p->n,n)) return p->r;
    return -1;
}
/* F 寄存器名集中校验：与 reg_ck 同一套失败纪律——记账 → 编码轮末 rc=3、点名、不留产物。
 * 只查表，不做「f+数字」宽松解析：`f032`、`f1x`、`f-1` 都应被拒，宽松解析迟早放进来一个
 * 表里没有的名字（与 REGTAB 只认别名表同理）。 */
static int freg_ck(const char*n,const char*op){
    int r=find_freg(n);
    if(r<0 && ASM.ASM_FINAL){
        if(ASM.NBADREG<4)
            snprintf(ASM.BADREG[ASM.NBADREG],sizeof(ASM.BADREG[0]),"%s（%s，F 指令要 f0..f31）",n,op);
        ASM.NBADREG++;
    }
    return r;
}
/* F 寄存器面白盒自检（TRV_FREG_SELFTEST=1，只报不写产物）：表与判据一起验。
 * 表自身的一致性（32 行、名字 f<下标>、值连续）用 find_freg 查；非法名的拒绝用 freg_ck 查，
 * 但临时关掉 ASM_FINAL——自检期间的预期失败不该记进 BADREG（否则 rc=3 的口径被自检污染）。 */
static int freg_selftest(void){
    int n=0,bad=0,rows=0;
    for(const FRegDef*p=FRTAB;p->n;p++) rows++;
    n++; if(rows!=32){ bad++; fprintf(stderr,"FREG_SELFTEST 表行数 %d（应为 32）\n",rows); }
    for(int r=0;r<32;r++){
        char nm[8]; snprintf(nm,sizeof(nm),"f%d",r);
        n++; if(find_freg(nm)!=r){ bad++; fprintf(stderr,"FREG_SELFTEST %s 应查得 %d\n",nm,r); }
    }
    n++; if(freg_ck("f0","SELFTEST")!=0){ bad++; fprintf(stderr,"FREG_SELFTEST f0 未走通 freg_ck\n"); }
    n++; if(freg_ck("f31","SELFTEST")!=31){ bad++; fprintf(stderr,"FREG_SELFTEST f31 未走通 freg_ck\n"); }
    { /* 非法名：整数名、越界、负号、空、补零写法——宽松解析会放进表外的名字 */
        int was=ASM.ASM_FINAL; ASM.ASM_FINAL=0;
        const char *badn[]={"x1","f32","f-1","","f01",NULL};
        for(int k=0;badn[k];k++){
            n++; if(freg_ck(badn[k],"SELFTEST")!=-1){
                bad++; fprintf(stderr,"FREG_SELFTEST 非法名 \"%s\" 被放行\n",badn[k]); }
        }
        ASM.ASM_FINAL=was;
    }
    fprintf(stderr,"FREG_SELFTEST %d/%d rows=%d%s\n",n-bad,n,rows,bad?" FAIL":"");
    return bad;
}
/* 操作数个数不符：只在编码轮报（asm_line 每行被走三轮，早报会重复三遍）。 */
static void asm_nops(const char *op,int want,const char *form,int got,const char *line){
    if(ASM.ASM_FINAL)
        fprintf(stderr,"[asm] %s 需要 %d 个操作数（%s），实得 %d（line: %s）\n",
                op,want,form,got,line);
}
/* `imm(rs1)` → (imm, 整数寄存器号)。与 fmt==1/2 里那段手写解析同义，抽出来给 F 访存用；
 * 缺括号即 -1（`FLW f0, a0` 这种把地址寄存器裸写的形态直接拒，不猜——位置约定在 F 指令上
 * 已经有一处反例：比较的 rd 是整数、算术的 rd 是 freg，猜不得）。 */
static int asm_imm_reg(char *s,long *imm,const char *op){
    char *par=NULL;                    /* 手工找 '('：strchr 属 ty_strchr 棘轮通道，不占 */
    { char *t=s; while(*t){ if(*t=='('){ par=t; break; } t++; } }
    if(!par) return -1;
    *par=0;
    long v=atol(s);
    char rr[32]; snprintf(rr,sizeof(rr),"%s",par+1);
    /* 不用 strchr 截 ')'：编译器源码里 strchr 是受棘轮管的「类型串通道」（ty_strchr 15），
       这里是寄存器名解析、不该占那条通道。手工截断即可（与 fmt==1/2 老代码同义）。 */
    { int k=0; while(rr[k] && rr[k]!=')') k++; rr[k]=0; }
    int r=reg_ck(rr,op);
    *par='(';
    *imm=v;
    return r;
}
static const char* regname(int r){
    static char buf[8];
    switch(r){
        case 0:return "zero"; case 1:return "ra"; case 2:return "sp";
        case 3:return "gp"; case 4:return "tp";
        case 5:return "t0"; case 6:return "t1"; case 7:return "t2";
        case 8:return "s0"; case 9:return "s1";
        case 10:return "a0"; case 11:return "a1"; case 12:return "a2"; case 13:return "a3";
        case 14:return "a4"; case 15:return "a5"; case 16:return "a6"; case 17:return "a7";
        case 18:return "s2"; case 19:return "s3"; case 20:return "s4"; case 21:return "s5";
        case 22:return "s6"; case 23:return "s7"; case 24:return "s8"; case 25:return "s9";
        case 26:return "s10"; case 27:return "s11";
        case 28:return "t3"; case 29:return "t4"; case 30:return "t5"; case 31:return "t6";
    }
    snprintf(buf,sizeof(buf),"x%d",r); return buf;
}

/* ===================== 词法分析 ===================== */
/* 45-trit 全精度整型：宿主 gcc 用 tri_wide；自举（trirv_cc 编自身）用
 * 原生 45-trit long（9 tryte）。0.1.20 去 tri_wide 依赖的抽象层。 */
#include "wide.h"

typedef enum { TK_EOF,TK_ID,TK_NUM,TK_STR,TK_KW,TK_OP,TK_ERR } TokKind;   /* TK_ERR：词法层已报错的字面量（S4） */
/* 枚举常量（B7-e）：enum 成员 → 编译期值，迁入统一表 SK_ENUMC——parse_type 注册、
 * parse_primary / named_const 查找；获得真块作用域（出块 sym_close 截断，反向扫描 =
 * 内层遮蔽外层）。原 LEX.ENUMC 平表（256 定容硬上限）退役。 */
typedef struct {
    TokKind kind;
    tri_wide numw;      /* TK_NUM 全 45-trit 精度 */
    char *s;            /* TK_ID/TK_KW/TK_OP 文本, TK_STR 解码字节 */
    int slen;           /* TK_STR 长度 */
    int line;           /* 源行号（0=未记，tok_push 用 LEXLINE 补） */
} Token;
/* ---- token 分段表（3a-1b-1；W5.1 按需流式）----
 * 4096 token/段；tok_at 按需触发 lex_more，tok_release 在 parse 边界回收已消费整段。 */
#define TOK_SEG_SIZE 4096                    /* 4096 token/段（设计稿 §二）。显式十进制：TriRV 的 << 是×3^k（三值移位），1<<12=3^12 会把段放大 129.7 倍 */
#define TOK_SEG_MAX   512                    /* 512×4096=2,097,152 token；超帽硬报错 */
typedef struct { Token *tok; int cap; int base; } TokSeg;
/* ---- 模块状态 LEX（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 LEX.<成员>（不写 CX.xxx->）。 */
typedef struct LexState {
    TokSeg SEG[TOK_SEG_MAX];
    int NSEG;
    int NTOK;
    int IPOS;
    int LEXLINE;
    int ANON_SEQ;
    char **STAB;
    unsigned STABC;
    unsigned STABN;
    int FLOAT_SEEN;   /* 本文件出现过浮点类型名（parse_type 置位）：语义走查 fsem 的总开关 */
    const char *P;    /* W5.1：流式 lex 当前扫描位置（源文本在 parse 期保活） */
    int LEX_DONE;     /* W5.1：EOF token 已入流 */
    int LEX_BAD;      /* W5.1：词法当前逻辑行已报错（与 parser 的 CX.err_bad 隔离） */
    int SEG_LIVE;     /* W5.1：当前存活 token 段数 */
    int SEG_LIVE_PEAK;/* W5.1：存活 token 段数峰值（×184,320 = token 段内存峰值） */
    tri_uw LITLIM;    /* 字面量上界（host 3^45-1 / guest TRI_UMAX） */
} LexState;
static LexState LEX;          /* 零初始化；非零默认值见 cx_init() */
static Token TOK_NIL;         /* 越界读哨兵：零初始化即 kind=TK_EOF、s=NULL、slen=0、line=0 */

/* 回溯保存栈（设计稿 §三）：元素是 int 下标（不是 Token*），与分段表天然兼容。
 * TOK_SAVE()/TOK_SAVE_AT(p) 压栈；TOK_RESTORE() 弹栈并写回 IPOS；TOK_DROP() 只弹栈不写回
 * （快路径成功后丢弃保存点）。栈满/栈空都是内部一致性错误，硬报错。 */
static int TOK_SAVED[32];
static int TOK_SP;
static void tok_internal_fatal(const char*w){ fprintf(stderr,"trirv_cc: internal: %s\n",w); exit(1); }
static void tok_save_at(int pos){
    if(TOK_SP>=32) tok_internal_fatal("token save stack overflow");
    TOK_SAVED[TOK_SP++]=pos;
}
static void tok_restore(void){
    if(TOK_SP<=0) tok_internal_fatal("token save stack underflow");
    LEX.IPOS=TOK_SAVED[--TOK_SP];
}
static void tok_drop(void){
    if(TOK_SP<=0) tok_internal_fatal("token save stack underflow");
    TOK_SP--;
}
#define TOK_SAVE()     tok_save_at(LEX.IPOS)
#define TOK_SAVE_AT(p) tok_save_at(p)
#define TOK_RESTORE()  tok_restore()
#define TOK_DROP()     tok_drop()
static void lex_more(int need);   /* W5.1：按需推进词法，直到已有 need 个 token 或 EOF */
/* 段表访问器：越界/空洞一致地返回 &TOK_NIL（TK_EOF、s=NULL）——旧实现的越界读是 UB。
 * W5.1：i 超出已产生 token 时按需推进 lexer（不再在 parse 前一次性分配全部段）。 */
static Token *tok_at(int i){
    int s, off;
    if(i>=0&&i>=LEX.NTOK&&!LEX.LEX_DONE) lex_more(i+1);
    if(i<0||i>=LEX.NTOK) return &TOK_NIL;
    s=i/TOK_SEG_SIZE; off=i%TOK_SEG_SIZE;
    if(s>=LEX.NSEG||!LEX.SEG[s].tok||off>=LEX.SEG[s].cap) return &TOK_NIL;
    return &LEX.SEG[s].tok[off];
}
/* 1b-1-release：语句/顶层声明边界回收已消费的整段。只在保存栈为空且无前端诊断时执行
 * （错误恢复可能回看更早的 token）；下界 = IPOS-12（tok_context 的诊断回看窗口）。
 * 只 free 整段，当前段与之后段保留；释放出的空洞供 AST/记录分配复用。 */
static int TOK_SEG_FREED;
static void tok_release(void){
    int limit, s, i;
    if(TOK_SP!=0||CX.err_cnt!=0) return;
    limit=LEX.IPOS-12;
    if(limit<=0) return;
    s=limit/TOK_SEG_SIZE;
    if(s>LEX.NSEG) s=LEX.NSEG;
    for(i=0;i<s;i++){
        if(LEX.SEG[i].tok&&LEX.SEG[i].base+LEX.SEG[i].cap<=limit){
            free(LEX.SEG[i].tok); LEX.SEG[i].tok=NULL; LEX.SEG[i].cap=0; LEX.SEG[i].base=0;
            LEX.SEG_LIVE--; TOK_SEG_FREED++;
        }
    }
}
static int isid0(int c){ return isalpha(c)||c=='_'; }
static int isidc(int c){ return isalnum(c)||c=='_'; }

static void tok_push(Token t){
    int s, off;
    if(!t.line) t.line=LEX.LEXLINE;
    s=LEX.NTOK/TOK_SEG_SIZE; off=LEX.NTOK%TOK_SEG_SIZE;
    if(s>=TOK_SEG_MAX) tok_internal_fatal("token segment table exhausted");
    if(!LEX.SEG[s].tok){
        LEX.SEG[s].tok=malloc((size_t)TOK_SEG_SIZE*sizeof(Token));
        if(!LEX.SEG[s].tok) tok_internal_fatal("out of memory (token segment)");
        LEX.SEG[s].cap=TOK_SEG_SIZE;
        LEX.SEG[s].base=s*TOK_SEG_SIZE;
        LEX.SEG_LIVE++;
        if(LEX.SEG_LIVE>LEX.SEG_LIVE_PEAK) LEX.SEG_LIVE_PEAK=LEX.SEG_LIVE;
        if(LEX.NSEG<=s) LEX.NSEG=s+1;
    }
    LEX.SEG[s].tok[off]=t;
    LEX.NTOK++;
}
static int is_kw(const char*s){
    static const char*kw[]={"int","char","void","unsigned","signed","struct","union","va_list","__tint2","__tint","__tbool",
        "if","else","while","do","for","return","break","continue","typedef","const","goto","switch","case","default","else","extern",
        "_Complex","__real__","__imag__",
        "sizeof","enum","static","inline","register","auto","long","short","double","float",
        "__attribute__","volatile",
        "_Alignof",          /* C11；C23 的 alignof 由 <stdalign.h> 等价内建宏给出 */
        "_Static_assert",    /* C11；C23 的 static_assert 同为关键字 */
        "typeof","typeof_unqual",   /* C11 / C23 */
        "__typeof","__typeof__",     /* GNU 拼写，等同 typeof */
        "restrict","__restrict","__restrict__",   /* C99 限定符及 GNU 拼写（at()/accept() 只认 KW/OP 词性） */
        "bool","_Bool",                 /* C99 _Bool / C23 bool（2026-12-05：此前 bool 是预处理宏 → int，无 0/1 归一）*/
        "_Noreturn","__noreturn__",                /* C11 */
        "_Atomic",                                 /* C11：见 parse_type（诚实拒绝） */
        "constexpr",                 /* C23（auto 已在表内作存储类）*/
        "_Generic",                   /* C11 */
        "_Alignas",                   /* C11（2026-12-05：声明说明符任意位置） */
        "_Thread_local",              /* C11；单线程 VM 上等价 static 存储 */
        "_BitInt",                    /* C23 位精度整数（N=1..64；>64 出主线，ADR-43） */
        NULL};   /* 批次 6.3a/0.1.16：sizeof/存储类入 KW */
    for(int i=0;kw[i];i++) if(!strcmp(s,kw[i])) return 1;
    return 0;
}
static void alias_add(const char*a,const char*b);
static void weakg_add(const char*n);   /* 弱别名注册（定义见 find_label 区）*/
static const char*alias_follow(const char*n);       /* 弱别名跟随：a → b 的体（find_label 区）*/

/* ===================== 0.1.15 预处理器 =====================
 * 行指令：define/undef/include/ifdef/ifndef/if/else/elif/endif/pragma。
 * 对象宏/函数宏展开（深度帽 64）；#include 相对当前文件 + -I 搜索；
 * 找不到的头文件=硬错误（2026-12-04）。
 * 宏状态按源文件重置（每个源文件=独立预处理单元）。
 * 2026-12-05：C99 变参宏（`...`/`__VA_ARGS__`、GNU `args...`、`, ## __VA_ARGS__`）。
 * 此前形参表遇非标识符字符（`...` 即是）原地死循环——c-testsuite 00083/84/85/97
 * 四例 >300s 不返回（语料门禁跑的是 tri-tcc，未覆盖）。同批改诚实：宏名/形参名
 * 超长、形参数 >16 硬错误（此前静默截断）；宏表与宏体动态化（此前第 513 个宏、
 * 宏体第 4096 字节起静默丢弃）。 */
typedef struct { char *name; char *body; int funclike;
                 char *params[16]; int nparams;
                 int variadic; char vaname[128];   /* `...`=__VA_ARGS__；GNU `name...`=name */
               } PMacro;
/* ---- 模块状态 PP（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 PP.<成员>（不写 CX.xxx->）。 */
typedef struct PpState {
    PMacro *PMACROS;
    int NPMAC;
    int CAPPMAC;
    char *PP_INC[16];
    int NPPINC;
    const char *PP_DIR;
    char *PP_OUT;
    int out_n;
    int PP_CAP;
    /* 当前预处理文件名/物理行号（include 缺失等诊断用）。递归进入 #include 时
     * 由调用者保存并在返回后恢复；续行按物理行计数，诊断行号与源文件一致。 */
    const char *PP_FILE;
    int PP_LINE;
} PpState;
static PpState PP;          /* 零初始化；非零默认值见 cx_init() */

static PMacro *pp_new_macro(const char *name, const char *body);

static char* pp_strdup(const char*s){
    int n=strlen(s); char*p=malloc(n+1); memcpy(p,s,n+1); return p;
}
static void pp_putc(char **out,int *n,int *cap,char c){
    if(*n+1>=*cap){ *cap=*cap?*cap*2:4096; *out=realloc(*out,*cap); }
    (*out)[(*n)++]=c; (*out)[*n]=0;
}
static void pp_puts(char **out,int *n,int *cap,const char*s){
    while(*s) pp_putc(out,n,cap,*s++);
}
static PMacro* pp_find(const char*name){
    for(int i=PP.NPMAC-1;i>=0;i--) if(!strcmp(PP.PMACROS[i].name,name)) return &PP.PMACROS[i];
    return NULL;
}
static void pp_undef(const char*name){
    for(int i=PP.NPMAC-1;i>=0;i--) if(!strcmp(PP.PMACROS[i].name,name)){
        free(PP.PMACROS[i].name); free(PP.PMACROS[i].body);
        for(int k=0;k<PP.PMACROS[i].nparams;k++) free(PP.PMACROS[i].params[k]);
        PP.PMACROS[i]=PP.PMACROS[--PP.NPMAC]; return;
    }
}
static char* pp_readfile(const char*path){
    FILE*fp=fopen(path,"r"); if(!fp) return NULL;
    fseek(fp,0,SEEK_END); long sz=ftell(fp); fseek(fp,0,SEEK_SET);
    char*buf=malloc((size_t)sz+2);
    if(!buf){ fclose(fp); return NULL; }
    if(fread(buf,1,(size_t)sz,fp)!=(size_t)sz){ fclose(fp); free(buf); return NULL; }
    buf[sz]=0; fclose(fp); return buf;
}
static char* pp_dirname(const char*path){
    const char*sl=strrchr(path,'/');
    if(!sl) return pp_strdup(".");
    int n=(int)(sl-path); char*d=malloc(n+1); memcpy(d,path,n); d[n]=0; return d;
}
static int pp_isid0(int c){ return isalpha(c)||c=='_'; }
static int pp_isidc(int c){ return isalnum(c)||c=='_'; }

static void pp_expand(const char *s, int depth, char **out, int *n, int *cap);

/* 函数宏实参：按顶层逗号切分（字符串/括号感知）。
 * 返回实参数；超过 max 返回 -1（此前第 max+1 个起静默丢弃）。
 * 2026-12-06：末尾空实参入列——`F(x,)` 的第二个实参是空（此前逗号后循环即退，实参数少一个、
 * 整个调用不展开）。 */
static int pp_split_args(const char *s, char **args, int max){
    int n=0; const char *p=s; int cont=1;      /* cont：上一个实参以逗号结束，后面还有一个 */
    if(!*s) return 0;
    while(cont && n<max){
        char *a=malloc(strlen(p)+1); int k=0, dep=0; char q=0; cont=0;
        while(*p){
            char c=*p;
            if(q){ a[k++]=c; if(c=='\\'&&p[1]){ a[k++]=*++p; } else if(c==q) q=0; p++; continue; }
            if(c=='"'||c=='\''){ q=c; a[k++]=c; p++; continue; }
            if(c=='('){ dep++; a[k++]=c; p++; continue; }
            if(c==')'){ dep--; a[k++]=c; p++; continue; }
            if(c==','&&dep==0){ p++; cont=1; break; }
            a[k++]=c; p++;
        }
        a[k]=0; args[n++]=a;
    }
    if(*p||cont){ for(int i=0;i<n;i++) free(args[i]); return -1; }
    return n;
}
/* 保证 out 还能再写 extra 个字符（含结尾 NUL）。 */
static void pp_reserve(char **out,int *n,int *cap,int extra){
    if(*n+extra+1>*cap){
        int nc=*cap?*cap:1024; while(*n+extra+1>nc) nc*=2;
        *out=realloc(*out,(size_t)nc); *cap=nc;
    }
}
/* 实参原文去首尾空白后写入。 */
static void pp_put_raw(char **out,int *n,int *cap,const char *a){
    int len=(int)strlen(a);
    while(len>0&&(a[0]==' '||a[0]=='\t'||a[0]=='\n')){ a++; len--; }
    while(len>0&&(a[len-1]==' '||a[len-1]=='\t'||a[len-1]=='\n')) len--;
    pp_reserve(out,n,cap,len);
    memcpy((*out)+*n,a,(size_t)len); *n+=len; (*out)[*n]=0;
}
/* `# 形参` → 字符串字面量（C11 6.10.3.2）：实参取未展开的原文；去首尾空白，中间空白序列压成一个
 * 空格；字符常量与字符串字面量里的 " 与 \ 前各补一个反斜杠。 */
static void pp_stringize(char **out,int *n,int *cap,const char *a){
    const char *p=a; char q=0; int esc=0, sp=0;
    while(*p==' '||*p=='\t'||*p=='\n') p++;
    pp_putc(out,n,cap,'"');
    for(; *p; p++){
        char c=*p;
        if(q){
            if(c=='\\'){ pp_putc(out,n,cap,'\\'); pp_putc(out,n,cap,'\\'); esc=p[1]!=0; continue; }
            if(c=='"'||c=='\''){ pp_putc(out,n,cap,'\\'); pp_putc(out,n,cap,c); if(!esc&&c==q) q=0; esc=0; continue; }
            pp_putc(out,n,cap,c); esc=0; continue;
        }
        if(c=='"'||c=='\''){
            q=c; if(sp){ pp_putc(out,n,cap,' '); sp=0; }
            pp_putc(out,n,cap,'\\'); pp_putc(out,n,cap,c); continue;
        }
        if(c==' '||c=='\t'||c=='\n'){ sp=1; continue; }
        if(sp){ pp_putc(out,n,cap,' '); sp=0; }
        pp_putc(out,n,cap,c);
    }
    pp_putc(out,n,cap,'"');
}
/* 宏体里 `#` 之后是不是形参：是则字符串化并返回宏体里的新位置，否则返回 NULL。 */
static const char *pp_hash_param(const char *p, char **params, int np, char **args,
                                 char **out, int *n, int *cap){
    const char *q=p+1; while(*q==' '||*q=='\t') q++;
    if(pp_isid0((unsigned char)*q)){
        const char *e=q; while(pp_isidc((unsigned char)*e)) e++;
        int len=(int)(e-q);
        if(len<255){ char name[256]; memcpy(name,q,(size_t)len); name[len]=0;
            for(int i=0;i<np;i++) if(!strcmp(params[i],name)){
                pp_stringize(out,n,cap,args[i]); return e; } }
    }
    return NULL;
}
/* 粘接结果必须是一个合法的预处理记号：标识符 / pp-数（可带前导 `.`）、2–3 字符的多字符运算符、
 * 或「编码前缀 + 字面量」。否则是未定义行为——clang 报错，这里同样报错而不是编出坏记号。 */
static int pp_paste_ok(const char *s,int len){
    static const char *ops[]={"<<=",">>=","...","==","!=","<=",">=","&&","||","<<",">>","++","--","->",
        "*=","/=","%=","+=","-=","&=","^=","|=","##",NULL};
    int allid=1, k=(s[0]=='.')?1:0;
    if(len<=1) return 1;
    for(int i=k;i<len;i++) if(!pp_isidc((unsigned char)s[i])){ allid=0; break; }
    if(allid) return 1;
    for(int i=0;ops[i];i++) if((int)strlen(ops[i])==len&&!memcmp(ops[i],s,(size_t)len)) return 1;
    if((s[0]=='L'||s[0]=='u'||s[0]=='U')&&(s[1]=='"'||s[1]=='\'')) return 1;
    if(len>2&&!memcmp(s,"u8",2)&&(s[2]=='"'||s[2]=='\'')) return 1;
    return 0;
}
/* 函数宏宏体替换：形参名 → 实参展开（C11 6.10.3）。
 *  - `# 形参` → 字符串字面量（pp_stringize），实参取未展开的原文；
 *  - `a ## b` → 粘接：左操作数是输出里已写入的最后一个记号，右操作数是形参（取未展开的实参原文）
 *    或下一个记号；形参后紧跟 `##` 时它自己也取原文、不展开（粘接之后才由再扫描展开）。
 *    GNU 逗号粘贴惯用法 `, ## __VA_ARGS__`：变参为空时连同前面的逗号一并吃掉；非空时不校验
 *    粘接结果（逗号紧贴变参原文，写出来的程序不变）。
 *  2026-12-06（M2-2）之前 # 与 ## 只是原样抄进输出，`#define S(x) #x` 与一般 `a##b` 都编不过
 *  （词法层报内部转储 / `expect ';' got 'end of file'`）。宏体的字符串字面量是单个记号：里面的
 *  内容不参与形参替换。 */
static void pp_subst(const char *body, char **params, int np, char **args,
                     char **out, int *n, int *cap, int depth, int isobj){
    const char *p=body; int seen=0;          /* seen：## 之前宏体里已有记号 */
    while(*p){
        if(*p=='"'||*p=='\''){
            char q=*p; pp_putc(out,n,cap,*p++);
            while(*p){
                if(*p=='\\'&&p[1]){ pp_putc(out,n,cap,*p++); pp_putc(out,n,cap,*p++); continue; }
                pp_putc(out,n,cap,*p); if(*p==q){ p++; break; } p++;
            }
            seen=1; continue;
        }
        if(p[0]=='#'&&p[1]=='#'){
            const char *r=p+2; while(*r==' '||*r=='\t') r++;
            const char *rt=r; int rlen=0;
            if(pp_isid0((unsigned char)*r)){
                const char *e=r; while(pp_isidc((unsigned char)*e)) e++;
                int len=(int)(e-r); char name[256]; int hit=-1;
                if(len<255){ memcpy(name,r,(size_t)len); name[len]=0;
                    for(int i=0;i<np;i++) if(!strcmp(params[i],name)){ hit=i; break; } }
                if(hit>=0){ rt=args[hit]; rlen=(int)strlen(rt); }
                else { rt=r; rlen=len; }
                p=e;
            } else if(*r){ rt=r; rlen=1; p=r+1; }
            else { cx_errorf("error: '##' cannot appear at end of macro expansion\n"); break; }
            if(!seen){ cx_errorf("error: '##' cannot appear at start of macro expansion\n"); }
            while(rlen>0&&(*rt==' '||*rt=='\t'||*rt=='\n')){ rt++; rlen--; }
            while(rlen>0&&(rt[rlen-1]==' '||rt[rlen-1]=='\t'||rt[rlen-1]=='\n')) rlen--;
            int e=*n; while(e>0&&((*out)[e-1]==' '||(*out)[e-1]=='\t'||(*out)[e-1]=='\n')) e--;
            int b=e; while(b>0&&pp_isidc((unsigned char)(*out)[b-1])) b--;
            if(b==e&&e>0) b=e-1;
            if(rlen>0){
                if(e>b&&!(e-b==1&&(*out)[b]==',')){
                    char cat[600]; int slen=e-b+rlen;
                    if(slen>=(int)sizeof(cat)){ fprintf(stderr,"error: pasted token too long\n"); exit(1); }
                    memcpy(cat,(*out)+b,(size_t)(e-b)); memcpy(cat+(e-b),rt,(size_t)rlen);
                    if(!pp_paste_ok(cat,slen)){
                        cx_errorf("error: pasting formed '%.*s', an invalid preprocessing token\n",
                                slen>200?200:slen,cat); rlen=0;
                    }
                }
                pp_reserve(out,n,cap,rlen);
                memmove((*out)+e+rlen,(*out)+e,(size_t)(*n-e+1));
                memcpy((*out)+e,rt,(size_t)rlen);
                *n+=rlen;
            } else if(e-b==1&&(*out)[b]==','){
                memmove((*out)+b,(*out)+e,(size_t)(*n-e+1)); *n-=e-b;
            }
            continue;
        }
        if(*p=='#'){
            if(isobj){ pp_putc(out,n,cap,*p++); seen=1; continue; }   /* 对象宏里 `#` 是普通记号 */
            const char *nx=pp_hash_param(p,params,np,args,out,n,cap);
            if(!nx){ cx_errorf("error: '#' is not followed by a macro parameter\n"); pp_putc(out,n,cap,*p++); continue; }
            p=nx; seen=1; continue;
        }
        if(pp_isid0((unsigned char)*p)){
            const char *q=p; while(pp_isidc((unsigned char)*q)) q++;
            int len=(int)(q-p); char name[256];
            seen=1;
            if(len<255){ memcpy(name,p,len); name[len]=0;
                int hit=-1;
                for(int i=0;i<np;i++) if(!strcmp(params[i],name)){ hit=i; break; }
                if(hit>=0){
                    const char *r=q; while(*r==' '||*r=='\t') r++;
                    if(r[0]=='#'&&r[1]=='#') pp_put_raw(out,n,cap,args[hit]);   /* 粘接的左操作数：原文 */
                    else pp_expand(args[hit], depth+1, out, n, cap);
                    p=q; continue; }
            }
            while(p<q) pp_putc(out,n,cap,*p++);
            continue;
        }
        if(*p!=' '&&*p!='\t'&&*p!='\n') seen=1;
        pp_putc(out,n,cap,*p++);
    }
}
/* __VA_OPT__(…) 改写：keep=0 删除整个构造；keep=1 换成括号内内容（括号按平衡配对，
 * 跳过其中的字符串/字符字面量）。不含该构造时返回 NULL。 */
static char* pp_va_opt(const char*body,int keep){
    char*out=NULL; int on=0,ocap=0;
    const char*p=body;
    if(!strstr(body,"__VA_OPT__")) return NULL;
    pp_putc(&out,&on,&ocap,0); on=0;
    while(*p){
        if(*p=='"'||*p=='\''){
            char q=*p; pp_putc(&out,&on,&ocap,*p++);
            while(*p){ pp_putc(&out,&on,&ocap,*p);
                if(*p=='\\'&&p[1]){ p++; pp_putc(&out,&on,&ocap,*p); }
                else if(*p==q){ p++; break; }
                p++; }
            continue;
        }
        if(!strncmp(p,"__VA_OPT__",10)&&!pp_isidc((unsigned char)p[10])){
            const char*q=p+10; while(*q==' '||*q=='\t')q++;
            if(*q=='('){
                int d=0; char qq=0; const char*st=q; const char*e=q;
                while(*e){
                    char c=*e;
                    if(qq){ if(c=='\\'&&e[1]) e++; else if(c==qq) qq=0; e++; continue; }
                    if(c=='"'||c=='\''){ qq=c; e++; continue; }
                    if(c=='(') d++;
                    else if(c==')'){ d--; if(!d){ e++; break; } }
                    e++;
                }
                if(d==0){
                    if(keep){ const char*i=st+1; while(i<e-1) pp_putc(&out,&on,&ocap,*i++); }
                    p=e; continue;
                }
            }
        }
        pp_putc(&out,&on,&ocap,*p++);
    }
    return out;
}
/* t 指向调用实参表的左括号：返回配对右括号之后的位置（括号平衡，跳过字符串/字符字面量）；
 * 不配对返回 NULL。 */
static const char *pp_call_end(const char *t){
    const char *u=t+1; int d=1; char q=0;
    while(*u&&d>0){
        char c=*u;
        if(q){ if(c=='\\'&&u[1]) u++; else if(c==q) q=0; u++; continue; }
        if(c=='"'||c=='\''){ q=c; u++; continue; }
        if(c=='(') d++; else if(c==')'){ d--; if(!d) break; }
        u++;
    }
    return d==0?u+1:NULL;
}
/* 文本 s[0..len) 末尾的标识符是不是函数式宏名：是则返回该宏。 */
static PMacro *pp_tail_funclike(const char *s,int len){
    int e=len; while(e>0&&(s[e-1]==' '||s[e-1]=='\t')) e--;
    int b=e; while(b>0&&pp_isidc((unsigned char)s[b-1])) b--;
    if(e>b&&e-b<255){
        char nm[256]; memcpy(nm,s+b,(size_t)(e-b)); nm[e-b]=0;
        PMacro *m=pp_find(nm);
        if(m&&m->funclike) return m;
    }
    return NULL;
}
/* 预定义名 __LINE__ / __FILE__（C11 6.10.8.1；M2-3a B5）：用户没有 #define 它们时，由预处理器按当前行号、
 * 当前文件名替换——不是登记在宏表里的宏，所以 #line 改过的行号与文件名、#include 进来的头文件都自然生效。
 * 返回替换文本（调用方释放）；不是这两个名字返回 NULL。不建模 #undef __LINE__。 */
static char *pp_predef(const char *name){
    char *b; const char *c; size_t n=3;
    if(!strcmp(name,"__LINE__")){ b=malloc(16); if(b) snprintf(b,16,"%d",PP.PP_LINE); return b; }
    if(strcmp(name,"__FILE__")) return NULL;
    for(c=PP.PP_FILE?PP.PP_FILE:"";*c;c++) n+=(*c=='"'||*c=='\\')?2:1;
    b=malloc(n); if(!b) return NULL;
    char *w=b; *w++='"';
    for(c=PP.PP_FILE?PP.PP_FILE:"";*c;c++){ if(*c=='"'||*c=='\\') *w++='\\'; *w++=*c; }
    *w++='"'; *w=0;
    return b;
}
static void pp_expand(const char *s, int depth, char **out, int *n, int *cap){
    if(depth>64){ fprintf(stderr,"macro expansion too deep\n"); exit(1); }
    const char *p=s;
    while(*p){
        if(*p=='"'||*p=='\''){
            char q=*p; pp_putc(out,n,cap,*p++);
            while(*p){ pp_putc(out,n,cap,*p);
                if(*p=='\\'&&p[1]){ p++; pp_putc(out,n,cap,*p); }
                else if(*p==q){ p++; break; }
                p++;
            }
            continue;
        }
        if(p[0]=='/'&&p[1]=='/'){ while(*p&&*p!='\n') pp_putc(out,n,cap,*p++); continue; }
        if(p[0]=='/'&&p[1]=='*'){ pp_putc(out,n,cap,*p++); pp_putc(out,n,cap,*p++);
            while(*p&&!(p[0]=='*'&&p[1]=='/')) pp_putc(out,n,cap,*p++);
            if(*p){ pp_putc(out,n,cap,*p++); pp_putc(out,n,cap,*p++); } continue; }
        if(pp_isid0((unsigned char)*p)){
            const char *q=p; while(pp_isidc((unsigned char)*q)) q++;
            int len=(int)(q-p); char name[256];
            if(len>=255){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            memcpy(name,p,len); name[len]=0;
            PMacro *m=pp_find(name);
            if(!m){ char *pd=pp_predef(name);        /* __LINE__ / __FILE__：按当前行号、文件名替换 */
                     if(pd){ pp_expand(pd,depth+1,out,n,cap); free(pd); p=q; continue; } }
            if(!m){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            if(!m->funclike){
                /* 对象宏里的 `##` 同样粘接（C11 6.10.3.3；`#` 在对象宏里是普通记号）。绝大多数对象宏
                 * 不含 ##：先 strstr 再走替换路径，不给每次展开添分配。 */
                char *sub=NULL; int sn=0, scap=0; const char *body=m->body;
                if(strstr(body,"##")){
                    pp_putc(&sub,&sn,&scap,0); sn=0;
                    pp_subst(body,NULL,0,NULL,&sub,&sn,&scap,depth+1,1);
                    body=sub;
                }
                /* 替换列表末尾是函数式宏名、实参在其后的源码里（`#define NAME F2` +
                 * `NAME(11)`）：把调用接到替换文本后面整体再展开（C11 6.10.3.4 的「连同其后各
                 * 预处理记号再扫描」）。此前 F2 被孤立展开、后面的 (11) 原样留下，到链接期才报
                 * undefined reference。 */
                const char *t=q; while(*t==' '||*t=='\t') t++;
                int bl=(int)strlen(body); const char *ce=NULL;
                if(*t=='('&&pp_tail_funclike(body,bl)) ce=pp_call_end(t);
                if(ce){
                    char *comb=malloc((size_t)(bl+1+(ce-t)+1));
                    if(!comb){ fprintf(stderr,"oom\n"); exit(1); }
                    memcpy(comb,body,(size_t)bl); comb[bl]=' ';
                    memcpy(comb+bl+1,t,(size_t)(ce-t)); comb[bl+1+(ce-t)]=0;
                    pp_expand(comb,depth+1,out,n,cap); free(comb); free(sub); p=ce; continue;
                }
                pp_expand(body, depth+1, out, n, cap); free(sub); p=q; continue;
            }
            const char *r=q; while(*r==' '||*r=='\t') r++;
            if(*r!='('){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            /* 解析实参（括号平衡） */
            r++; const char *argstart=r; int dep=1; char qq=0;
            while(*r&&dep>0){
                char c=*r;
                if(qq){ if(c=='\\'&&r[1]) r++; else if(c==qq) qq=0; r++; continue; }
                if(c=='"'||c=='\''){ qq=c; r++; continue; }
                if(c=='(') dep++; else if(c==')'){ dep--; if(!dep) break; }
                r++;
            }
            if(dep!=0){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            char *argtext=malloc((size_t)(r-argstart)+1);
            memcpy(argtext,argstart,(size_t)(r-argstart)); argtext[r-argstart]=0;
            char *args[16]; int na=0;
            if(*argtext) na=pp_split_args(argtext,args,16);
            else if(m->nparams==1&&!m->variadic){ args[0]=pp_strdup(""); na=1; }   /* `F()`：一个空实参 */
            /* 实参数须等于形参数；变参宏：≥ 具名形参数（多出的并入变参） */
            if(na<0 || !((!m->variadic&&na==m->nparams)||(m->variadic&&na>=m->nparams))){
                while(p<q) pp_putc(out,n,cap,*p++);
                for(int i=0;i<na;i++) free(args[i]);
                free(argtext); continue;
            }
            char *params2[18]; char *args2[18]; int np2=m->nparams; char *vatext=NULL;
            for(int i=0;i<m->nparams;i++){ params2[i]=m->params[i]; args2[i]=args[i]; }
            if(m->variadic){
                int len=0; for(int i=m->nparams;i<na;i++) len+=(int)strlen(args[i])+2;
                vatext=malloc((size_t)len+1); if(!vatext){ fprintf(stderr,"oom\n"); exit(1); }
                vatext[0]=0;
                for(int i=m->nparams;i<na;i++){ if(i>m->nparams) strcat(vatext,", "); strcat(vatext,args[i]); }
                params2[np2]=m->vaname; args2[np2]=vatext; np2++;
            }
            /* __VA_OPT__(…)（C23 6.10.5.2）：变参实参为空 → 整体消失；否则换成括号内内容。
             * 此前被当普通标识符原样留在输出里（2026-12-05 覆盖面探针）。 */
            char *vo=NULL;
            if(m->variadic&&strstr(m->body,"__VA_OPT__")){
                int keep=0; const char*vt;
                for(vt=vatext;vt&&*vt;vt++) if(*vt!=' '&&*vt!='\t'){ keep=1; break; }
                vo=pp_va_opt(m->body,keep);
            }
            char *sub=NULL; int sn=0, scap=0; pp_putc(&sub,&sn,&scap,0); sn=0;
            pp_subst(vo?vo:m->body,params2,np2,args2,&sub,&sn,&scap,depth+1,0);
            /* 替换列表末尾拼出的函数式宏名，实参在其后的源码里——`CAT(F,2)(11)` → `F2(11)`：
             * 把紧跟的调用接到替换文本后面整体再展开，并把读指针推到该调用之后。 */
            {   const char *t=r+1; while(*t==' '||*t=='\t') t++;
                if(*t=='('&&pp_tail_funclike(sub,sn)){
                    const char *ce=pp_call_end(t);
                    if(ce){
                        char *comb=malloc((size_t)(sn+1+(ce-t)+1));
                        if(!comb){ fprintf(stderr,"oom\n"); exit(1); }
                        memcpy(comb,sub,(size_t)sn); comb[sn]=' ';
                        memcpy(comb+sn+1,t,(size_t)(ce-t)); comb[sn+1+(ce-t)]=0;
                        free(sub); sub=comb; r=ce-1;      /* 下方统一的 p=r; if(*p==')') p++ */
                    }
                }
            }
            pp_expand(sub,depth+1,out,n,cap);
            free(sub); free(vo); free(argtext); free(vatext);
            for(int i=0;i<na;i++) free(args[i]);
            p=r; if(*p==')') p++;
            continue;
        }
        pp_putc(out,n,cap,*p++);
    }
}

/* #if 表达式：defined(X) → 1/0；宏展开；四则/比较/逻辑 */
static long long pp_expr(const char **pp);
static long long pp_primary(const char **pp){
    const char *p=*pp;
    while(*p==' '||*p=='\t') p++;
    if(*p=='('){ p++; long long v=pp_expr(&p); while(*p==' ')p++; if(*p==')')p++; *pp=p; return v; }
    if(*p=='!'){ p++; *pp=p; return !pp_primary(pp); }
    if(*p=='-'){ p++; *pp=p; return -pp_primary(pp); }
    if(isdigit((unsigned char)*p)){ long long v=0; while(isdigit((unsigned char)*p)){ v=v*10+(*p-'0'); p++; }
        while(*p=='u'||*p=='U'||*p=='l'||*p=='L') p++;   /* 整型后缀（2026-12-05：此前不跳，
                            `0L + 1` 的 "L" 截断表达式 → 结果 0） */
        *pp=p; return v; }
    if(pp_isid0((unsigned char)*p)){
        const char*q=p; while(pp_isidc((unsigned char)*q))q++;
        char nm[256]; int len=(int)(q-p); if(len>255)len=255; memcpy(nm,p,len); nm[len]=0;
        *pp=q; PMacro*m=pp_find(nm); char*pd=NULL;
        if(!m){ pd=pp_predef(nm); if(!pd) return 0; }   /* #if __LINE__ … */
        char*sub=NULL; int sn=0,scap=0; pp_putc(&sub,&sn,&scap,0); sn=0;
        pp_expand(m?m->body:pd,1,&sub,&sn,&scap); free(pd);
        const char*sp=sub; long long v=pp_expr(&sp); free(sub); return v;
    }
    *pp=p; return 0;
}
static long long pp_mul(const char **pp){
    long long v=pp_primary(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(*p=='*'){ p++; *pp=p; v*=pp_primary(pp); }
        else if(*p=='/'){ p++; *pp=p; long long b=pp_primary(pp); if(b) v/=b; }
        else if(*p=='%'){ p++; *pp=p; long long b=pp_primary(pp); if(b) v%=b; }
        else break; }
    return v;
}
static long long pp_add(const char **pp){
    long long v=pp_mul(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(*p=='+'){ p++; *pp=p; v+=pp_mul(pp); }
        else if(*p=='-'){ p++; *pp=p; v-=pp_mul(pp); }
        else break; }
    return v;
}
static long long pp_cmp(const char **pp){
    long long v=pp_add(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(!strncmp(p,"<=",2)){ p+=2; *pp=p; v=v<=pp_add(pp); }
        else if(!strncmp(p,">=",2)){ p+=2; *pp=p; v=v>=pp_add(pp); }
        else if(*p=='<'){ p++; *pp=p; v=v<pp_add(pp); }
        else if(*p=='>'){ p++; *pp=p; v=v>pp_add(pp); }
        else if(!strncmp(p,"==",2)){ p+=2; *pp=p; v=v==pp_add(pp); }
        else if(!strncmp(p,"!=",2)){ p+=2; *pp=p; v=v!=pp_add(pp); }
        else break; }
    return v;
}
static long long pp_and(const char **pp){
    long long v=pp_cmp(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(!strncmp(p,"&&",2)){ p+=2; *pp=p; long long b=pp_cmp(pp); v=v&&b; } else break; }
    return v;
}
static long long pp_expr(const char **pp){
    long long v=pp_and(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(!strncmp(p,"||",2)){ p+=2; *pp=p; long long b=pp_and(pp); v=v||b; } else break; }
    return v;
}
/* 当前预处理文件所在目录（__has_include("…") 的检索起点；嵌套 #include 时由
   include 分支保存/恢复）。 */
/* include 路径的词法规范化（DEF-INCDOT-01，2026-12-13）：逐组件重排——丢掉空组件与 "."，用 "X/.." 抵消
 * 前一个普通组件；开头的 ".." 保留（lead 之后才允许抵消："./../x" 是 "../x"，不能吃成 "x"——那会把
 * 一个逃出沙箱的路径静默换成树内的另一个文件）。结果写进 dst（不长于 src），返回是否与 src 不同；
 * 容量不足返回 0 = 不规范化。 */
static int pp_lexnorm(char *dst,int cap,const char *src){
    const char *p; int abs=(src[0]=='/'), base=abs?1:0, pos=base, lead=base;
    if(cap<2||strlen(src)>=(size_t)cap) return 0;
    dst[0]='/';
    for(p=src+base;;){
        const char *q=p; int len;
        while(*q&&*q!='/') q++;
        len=(int)(q-p);
        if(len==1&&p[0]=='.') ;                                   /* "." 丢弃 */
        else if(len==2&&p[0]=='.'&&p[1]=='.'){
            if(pos>lead){ int k=pos;                             /* 前面有普通组件：连同它前面的斜线一起抵消 */
                while(k>base&&dst[k-1]!='/') k--;
                pos=(k>base)?k-1:base; }
            else{                                                 /* 开头的 ".."：保留，之后不能再被抵消 */
                if(pos>base) dst[pos++]='/';
                dst[pos++]='.'; dst[pos++]='.'; lead=pos;
            }
        }else if(len>0){
            if(pos>base) dst[pos++]='/';
            memcpy(dst+pos,p,(size_t)len); pos+=len;
        }
        if(!*q) break;
        p=q+1;
    }
    if(pos==base&&!abs){ dst[0]='.'; pos=1; }
    dst[pos]=0;
    return strcmp(dst,src)!=0;
}
/* 打开 include：原始路径优先（宿主上原本打得开的路径一字不动）；打不开且能词法规范化时，用规范化后的
 * 路径重试，成功就把 full 换成实际打开的路径。VM 沙箱拒绝带 ".." 的路径（vm/vm.c 6.3b）：自举之后
 * "../../x" 这类 include 只有这样才解析得了——同一个编译器源码，宿主靠操作系统解析 `..`，guest 被沙箱
 * 拒（DEF-INCDOT-01，锁 tests/cc_include_dotdot.py）。开头的 ".." 规范化消不掉，仍被沙箱拒。 */
static FILE *pp_open_inc(char *full,int cap){
    FILE *fp=fopen(full,"r");
    if(!fp){                                       /* 原始路径打不开：词法规范化后重试 */
        char nm[2048];
        if(pp_lexnorm(nm,(int)sizeof nm,full)&&strcmp(nm,".")){ fp=fopen(nm,"r"); if(fp) snprintf(full,(size_t)cap,"%s",nm); }
    }
    return fp;
}
/* 头文件存在性：与 #include 同一检索顺序（绝对路径 / 双引号=当前目录→-I / 尖括号=-I） */
static int pp_include_exists(const char *path,int quoted){
    char full[2048];
    if(path[0]=='/'){ snprintf(full,sizeof(full),"%s",path); FILE*fp=pp_open_inc(full,(int)sizeof full); if(fp){ fclose(fp); return 1; } return 0; }
    if(quoted&&PP.PP_DIR){ snprintf(full,sizeof(full),"%s/%s",PP.PP_DIR,path);
        FILE*fp=pp_open_inc(full,(int)sizeof full); if(fp){ fclose(fp); return 1; } }
    for(int di=0;di<PP.NPPINC;di++){ snprintf(full,sizeof(full),"%s/%s",PP.PP_INC[di],path);
        FILE*fp=pp_open_inc(full,(int)sizeof full); if(fp){ fclose(fp); return 1; } }
    return 0;
}
/* C23 6.10.1 函数式操作符（2026-12-05）：在宏展开**之前**求值（实参不展开）。
 * __has_include(<h>|"h")：按 #include 的检索顺序判存在；
 * __has_c_attribute(x)：返回标准规定的值（未知为 0）；
 * __has_builtin / __has_attribute：本编译器除 __builtin_tri_lit 外无内建 → 0。 */
static long long pp_has_op(const char *op,const char *a,int len){
    while(len>0&&(a[0]==' '||a[0]=='\t')){ a++; len--; }
    while(len>0&&(a[len-1]==' '||a[len-1]=='\t')) len--;
    char arg[512]; int k=0;
    for(int i=0;i<len&&k<511;i++) if(a[i]!=' '&&a[i]!='\t') arg[k++]=a[i];
    arg[k]=0;
    if(!strcmp(op,"__has_include")){
        if(arg[0]=='<'&&k>1&&arg[k-1]=='>'){ arg[k-1]=0; return pp_include_exists(arg+1,0); }
        if(arg[0]=='"'&&k>1&&arg[k-1]=='"'){ arg[k-1]=0; return pp_include_exists(arg+1,1); }
        return 0;
    }
    if(!strcmp(op,"__has_c_attribute")){
        static const struct { const char*n; long long v; } ca[]={
            {"deprecated",201904LL},{"fallthrough",201904LL},{"maybe_unused",201904LL},
            {"nodiscard",202003LL},{"noreturn",202202LL},{"unsequenced",202207LL},
            {"reproducible",202207LL},{"likely",201803LL},{"unlikely",201803LL},{NULL,0}};
        for(int i=0;ca[i].n;i++) if(!strcmp(arg,ca[i].n)) return ca[i].v;
        return 0;
    }
    if(!strcmp(op,"__has_builtin")) return !strcmp(arg,"__builtin_tri_lit")?2001LL:0LL;
    return 0;
}
static long long pp_eval(const char *expr){
    /* defined(X)/defined X 先行替换；__has_include 等函数式操作符在宏展开前求值 */
    char *buf=NULL; int n=0,cap=0; pp_putc(&buf,&n,&cap,0); n=0;
    const char *p=expr;
    while(*p){
        {   static const char*fops[]={"__has_include","__has_c_attribute","__has_builtin","__has_attribute",NULL};
            int foi=-1;
            for(int k=0;fops[k];k++){ size_t L=strlen(fops[k]);
                if(!strncmp(p,fops[k],L)&&!pp_isidc((unsigned char)p[L])){ foi=(int)k; break; } }
            if(foi>=0){
                const char*q=p+strlen(fops[foi]); while(*q==' ')q++;
                long long r=0;
                if(*q=='('){
                    const char*a=q+1,*e=a; int d=0;
                    for(e=a;*e;e++){ if(*e=='(')d++; else if(*e==')'){ if(d==0) break; d--; } }
                    r=pp_has_op(fops[foi],a,(int)(e-a));
                    q=*e?e+1:e;
                } else {
                    cx_errorf("error: missing '(' after %s in preprocessor condition\n",fops[foi]); r=0; q=p+strlen(fops[foi]);
                }
                { char nb[32]; snprintf(nb,sizeof(nb),"%lld",r); pp_puts(&buf,&n,&cap,nb); }
                p=q; continue;
            }
        }
        if(!strncmp(p,"defined",7)&&!pp_isidc((unsigned char)p[7])){
            const char*q=p+7; while(*q==' ')q++;
            int paren=0; if(*q=='('){ paren=1; q++; while(*q==' ')q++; }
            const char*s2=q; while(pp_isidc((unsigned char)*q))q++;
            char nm[256]; int len=(int)(q-s2); if(len>255)len=255; memcpy(nm,s2,len); nm[len]=0;
            while(*q==' ')q++; if(paren&&*q==')')q++;
            pp_puts(&buf,&n,&cap, pp_find(nm)?"1":"0");
            p=q; continue;
        }
        pp_putc(&buf,&n,&cap,*p++);
    }
    char *exp=NULL; int en=0,ecap=0; pp_putc(&exp,&en,&ecap,0); en=0;
    pp_expand(buf,0,&exp,&en,&ecap);
    const char *ep=exp; long long v=pp_expr(&ep);
    free(buf); free(exp); return v;
}

typedef struct { int active, taken, parent; } PCond;
static void pp_process(char *src, const char *dir, int depth);
/* #include 的操作数（C11 6.10.2）：字面量 "…" / <…>，或经宏展开后成为其一。
 * 2026-12-05 覆盖面探针：非字面量操作数（`#define H "x.h"` + `#include H`）此前被
 * **静默跳过**——头文件不存在也编过。 */
static void pp_do_include(const char*q,const char*dir,int depth){
    char*ex=NULL; int en=0,ecap=0;
    while(*q==' '||*q=='\t')q++;
    if(!(*q=='"'||*q=='<')){
        pp_putc(&ex,&en,&ecap,0); en=0;
        pp_expand(q,0,&ex,&en,&ecap);
        q=ex; while(*q==' '||*q=='\t')q++;
    }
    if(!(*q=='"'||*q=='<')){
        cx_errorf("%s:%d: fatal error: #include expects \"FILENAME\" or <FILENAME>\n",
                PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE); return;
    }
    {
        char path[1024]; int pn=0;
        int quoted=(*q=='"');
        char close=quoted?'"':'>'; q++;
        while(*q&&*q!=close&&pn<1023) path[pn++]=*q++;
        path[pn]=0; if(*q)q++;
        char full[2048]; FILE*fp=NULL;
        /* 检索顺序：双引号 = 当前文件目录 → -I 列表；尖括号 = -I 列表。
         * 找不到=硬错误。2026-12-04 前此处静默跳过，include 路径配错
         * 后靠隐式声明继续编译——大体积构建里等于静默错编。 */
        if(path[0]=='/'){
            snprintf(full,sizeof(full),"%s",path);
            fp=pp_open_inc(full,(int)sizeof(full));
        } else if(quoted){
            snprintf(full,sizeof(full),"%s/%s",dir,path);
            fp=pp_open_inc(full,(int)sizeof(full));
        }
        for(int di=0;!fp&&di<PP.NPPINC;di++){
            snprintf(full,sizeof(full),"%s/%s",PP.PP_INC[di],path);
            fp=pp_open_inc(full,(int)sizeof(full));
        }
        if(!fp){
            fprintf(stderr,"%s:%d: fatal error: '%s' file not found\n",
                    PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,path);
            exit(1);
        }
        fclose(fp);
        char*sub=pp_readfile(full);
        if(sub){ char*idir=pp_dirname(full);
            const char*sf=PP.PP_FILE; int sl=PP.PP_LINE; const char*sd=PP.PP_DIR;
            PP.PP_FILE=full; PP.PP_LINE=0;
            pp_process(sub,idir,depth+1);
            PP.PP_FILE=sf; PP.PP_LINE=sl; PP.PP_DIR=sd;
            free(idir); free(sub); }
    }
    free(ex);
}
/* 注释先于宏处理删除（C11 翻译阶段 3 先于阶段 4）：注释里的字符（换行除外）换成空格——跨行的块
 * 注释仍占原来的行数，行号不变；字符串/字符字面量里的注释拼法不动；行注释以反斜杠结尾时续到
 * 下一行（先拼接、后删注释）；引号不跨物理行（`#error don't` 里的撇号不吞后文）。就地改写 src。
 * 此前注释原样进 #if 表达式、宏体与宏实参、留给词法器去删（2026-12-06 实测）：#if 表达式里夹
 * 块注释（常量 1 后跟注释再 `+ 0`）静默走假分支；`#define X 1` 后跟行注释时，展开出的注释起点
 * 吞掉同一行其后的源码；`#` 字符串化把注释抄进字符串；粘接运算符右侧的注释被当成操作数。 */
static void pp_strip_comments(char *s){
    int q=0, esc=0, lc=0, bc=0, splice=0;
    for(char *p=s; *p; p++){
        char c=*p;
        if(bc){
            if(c=='*'&&p[1]=='/'){ *p=' '; *++p=' '; bc=0; }
            else if(c!='\n') *p=' ';
            continue;
        }
        if(lc){
            if(c=='\n'){ if(!splice) lc=0; splice=0; }
            else { if(c=='\\') splice=1; else if(c!=' '&&c!='\t'&&c!='\r') splice=0; *p=' '; }
            continue;
        }
        if(c=='\\'&&p[1]=='\n'){ p++; continue; }          /* 续行：原样留给逻辑行拼接 */
        if(q){
            if(esc) esc=0;
            else if(c=='\\') esc=1;
            else if(c==q||c=='\n') q=0;
            continue;
        }
        if(c=='/'&&(p[1]=='/'||p[1]=='*')){         /* 先记种类、再抹空格 */
            int line=(p[1]=='/'); *p=' '; p[1]=' '; p++; lc=line; bc=!line; splice=0; continue;
        }
        if(c=='"'||c=='\'') q=c;
    }
}
/* 读一个逻辑行（续行：反斜杠 + 换行合并）到 *line（容量 *lcap，不够就倍增）；返回消耗的物理行数。 */
static int pp_read_line(const char **pp, char **line, int *lcap){
    const char *p=*pp; int ln=0, phys=1;
    while(*p && *p!='\n'){
        if(*p=='\\' && p[1]=='\n'){ p+=2; phys++; continue; }
        if(ln+1>=*lcap){ *lcap*=2; *line=realloc(*line,(size_t)*lcap); }
        (*line)[ln++]=*p++;
    }
    if(*p=='\n') p++;
    (*line)[ln]=0;
    *pp=p;
    return phys;
}
/* 行内字符串/字符字面量之外的括号差（左 − 右）。 */
static int pp_paren_delta(const char *s){
    int d=0; char q=0;
    for(; *s; s++){
        char c=*s;
        if(q){ if(c=='\\'&&s[1]) s++; else if(c==q) q=0; continue; }
        if(c=='"'||c=='\'') q=c;
        else if(c=='(') d++;
        else if(c==')') d--;
    }
    return d;
}
static void pp_process(char *src, const char *dir, int depth){
    PCond st[64]; int sp=0;
    PP.PP_DIR=dir;
    pp_strip_comments(src);
    st[0].active=1; st[0].taken=0; st[0].parent=1;
    const char *p=src;
    char *line=malloc(8192); int ln=0; int lcap=8192;
    while(*p||ln){
        /* 逻辑行（续行 \\ + \n 合并） */
        int phys=pp_read_line(&p,&line,&lcap); ln=(int)strlen(line);
        PP.PP_LINE+=phys; CX.err_bad=0;   /* S4：每个逻辑行重新记账 */
        if(getenv("PP_TRACE")) fprintf(stderr,"[ppt] %d %.*s\n",PP.out_n,ln<50?ln:50,line);
        const char *q=line; while(*q==' '||*q=='\t')q++;
        int active=st[sp].active;
        if(*q=='#'){
            q++; while(*q==' '||*q=='\t')q++;
            char d[32]; int dn=0;
            while(*q&&!isspace((unsigned char)*q)&&dn<31) d[dn++]=*q++;
            d[dn]=0;
            if(!strcmp(d,"define")&&active){
                while(*q==' ')q++;
                char name[256]; int nn=0;
                while(*q&&(pp_isidc((unsigned char)*q))&&nn<255) name[nn++]=*q++;
                name[nn]=0;
                if(!nn||pp_isidc((unsigned char)*q)){
                    cx_errorf("%s:%d: error: invalid or too-long macro name\n",PP.PP_FILE,PP.PP_LINE); goto skip; }
                int funclike=(*q=='(');
                char *params[16]; int np=0;
                int variadic=0; char vaname[128]="__VA_ARGS__";
                if(funclike){
                    q++;
                    while(*q&&*q!=')'){
                        while(isspace((unsigned char)*q))q++;
                        if(*q==')')break;
                        if(q[0]=='.'&&q[1]=='.'&&q[2]=='.'){ variadic=1; q+=3; }
                        else{
                            char pn[128]; int k=0;
                            while(*q&&(pp_isidc((unsigned char)*q))&&k<127) pn[k++]=*q++;
                            if(!k||pp_isidc((unsigned char)*q)){
                                cx_errorf("%s:%d: error: invalid character or too-long name in macro parameter list of '%s'\n",
                                        PP.PP_FILE,PP.PP_LINE,name); goto skip; }
                            pn[k]=0;
                            while(isspace((unsigned char)*q))q++;
                            if(q[0]=='.'&&q[1]=='.'&&q[2]=='.'){ variadic=1; memcpy(vaname,pn,(size_t)k+1); q+=3; }
                            else if(np<16) params[np++]=pp_strdup(pn);
                            else { fprintf(stderr,"%s:%d: error: too many macro parameters in '%s' (>16)\n",
                                           PP.PP_FILE,PP.PP_LINE,name); exit(1); }
                        }
                        while(isspace((unsigned char)*q))q++;
                        /* C 法：形参之间必须有逗号（`X Y` 曾被当成 `X,Y` 静默接受） */
                        if(*q!=','&&*q!=')'&&*q){
                            cx_errorf("%s:%d: error: ',' expected in macro parameter list of '%s'\n",
                                    PP.PP_FILE,PP.PP_LINE,name); goto skip; }
                        if(*q==',')q++;
                    }
                    if(*q==')')q++;
                }
                while(*q==' '||*q=='\t')q++;
                char *body=NULL; int bn=0, bcap=0; pp_putc(&body,&bn,&bcap,0); bn=0;
                pp_puts(&body,&bn,&bcap,q);
                pp_undef(name);
                PMacro*m=pp_new_macro(name,"");
                free(m->body); m->body=body;
                m->funclike=funclike; m->nparams=np; m->variadic=variadic;
                memcpy(m->vaname,vaname,sizeof(vaname));
                for(int i=0;i<np;i++) m->params[i]=params[i];
            } else if(!strcmp(d,"undef")&&active){
                while(*q==' ')q++; char name[256]; int nn=0;
                while(*q&&pp_isidc((unsigned char)*q)&&nn<255) name[nn++]=*q++;
                name[nn]=0; pp_undef(name);
            } else if(!strcmp(d,"include")&&active){
                pp_do_include(q,dir,depth);
            } else if(!strcmp(d,"ifdef")||!strcmp(d,"ifndef")){
                while(*q==' ')q++; char name[256]; int nn=0;
                while(*q&&pp_isidc((unsigned char)*q)&&nn<255) name[nn++]=*q++;
                name[nn]=0;
                int cond=pp_find(name)!=NULL;
                if(!strcmp(d,"ifndef")) cond=!cond;
                if(sp<63){ sp++; st[sp].parent=active; st[sp].taken=active&&cond;
                    st[sp].active=active&&cond; }
            } else if(!strcmp(d,"if")){
                int cond=(int)pp_eval(q);
                if(sp<63){ sp++; st[sp].parent=active; st[sp].taken=active&&cond;
                    st[sp].active=active&&cond; }
            } else if(!strcmp(d,"else")){
                if(sp>0){ st[sp].active=st[sp].parent&&!st[sp].taken;
                    if(st[sp].active) st[sp].taken=1; }
            } else if(!strcmp(d,"elif")){
                if(sp>0){ int cond=(st[sp].parent&&!st[sp].taken)?(int)pp_eval(q):0;   /* 非活动分支不求值 */
                    st[sp].active=st[sp].parent&&!st[sp].taken&&cond;
                    if(st[sp].active) st[sp].taken=1; }
            } else if(!strcmp(d,"endif")){
                if(sp>0) sp--;
            } else if(!strcmp(d,"pragma")){
                /* #pragma pack：TriRV 结构体成员一律占 9-tryte 槽，做不了紧排。
                 * 静默忽略会把偏移错位带到运行期——诚实拒绝（仅活动分支）。 */
                if(active){ const char*q2=q;
                    while(*q2==' '||*q2=='\t')q2++;
                    if(!strncmp(q2,"pack",4)&&!pp_isidc((unsigned char)q2[4])){
                        cx_errorf("%s:%d: fatal error: #pragma pack is not supported on TriRV (struct members are 9-tryte slots)\n",
                                PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE); goto skip;
                    }
                }
                /* 保留给词法器（#pragma weak 等） */
                pp_puts(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,"#pragma ");
                pp_puts(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,q);
                pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,'\n');
            } else if(!strcmp(d,"error")){
                /* C89 起 #error 必须使翻译失败。此前被当未知指令**静默忽略**——libc 头里的
                 * "#error unsupported platform" 守卫形同虚设（2026-12-05 覆盖面探针挖出）。
                 * 仅活动分支生效（#if 0 里的 #error 不算）。 */
                if(active){
                    while(*q==' '||*q=='\t')q++;
                    cx_errorf("%s:%d: fatal error: #error%s%s\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,*q?" ":"",q); goto skip;
                }
            } else if(!strcmp(d,"warning")){
                if(active){
                    while(*q==' '||*q=='\t')q++;
                    fprintf(stderr,"%s:%d: warning: %s\n",PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,q);
                }
            } else if(!strcmp(d,"line")){
                /* #line 数字 ["文件"]：改此后的诊断行号/文件名，__LINE__ / __FILE__ 随之（M2-3a B5） */
                if(active){
                    char*ex=NULL; int en=0,ecap=0; pp_putc(&ex,&en,&ecap,0); en=0;
                    pp_expand(q,0,&ex,&en,&ecap);
                    { const char*e=ex; long long nl=pp_expr(&e);
                      if(nl>0&&nl<=2000000000){
                          PP.PP_LINE=(int)nl-1;                        /* 下一行读入时 +1 */
                          { char mk[48]; snprintf(mk,sizeof(mk),"# %lld\n",nl);   /* 转写给词法器的行标记 */
                            pp_puts(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,mk); }
                      }
                      while(*e==' '||*e=='\t')e++;
                      if(*e=='"'){
                          char fn[1024]; int k=0; e++;
                          while(*e&&*e!='"'&&k<1023) fn[k++]=*e++;
                          fn[k]=0; PP.PP_FILE=strdup(fn);
                      } }
                    free(ex);
                }
            } else if(!strcmp(d,"elifdef")||!strcmp(d,"elifndef")){
                /* C23 6.10.4。此前被当未知指令忽略——直接落到 #else，宏取错值（静默错编）。
                 * 条件只在"外层活动且尚无分支命中"时才求值（非活动分支不求值）。 */
                if(sp>0){
                    int cond=0;
                    if(st[sp].parent&&!st[sp].taken){
                        char name[256]; int nn=0;
                        while(*q==' '||*q=='\t')q++;
                        while(*q&&pp_isidc((unsigned char)*q)&&nn<255) name[nn++]=*q++;
                        name[nn]=0;
                        if(!nn){
                            cx_errorf("%s:%d: error: macro name missing after #%s\n",
                                    PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,d); goto skip;
                        }
                        cond=pp_find(name)!=NULL;
                        if(!strcmp(d,"elifndef")) cond=!cond;
                    }
                    st[sp].active=st[sp].parent&&!st[sp].taken&&cond;
                    if(st[sp].active) st[sp].taken=1;
                }
            } else if(!strcmp(d,"ident")||!strcmp(d,"sccs")||!strcmp(d,"assert")||!strcmp(d,"unassert")){
                /* GNU 无语义指令：忽略 */
            } else if(active&&d[0]){
                /* 未知指令必须诊断（clang/gcc 同此）。此前一律静默忽略：#embed、#include_next、
                 * 拼错的 #inclued 都编过。仅活动分支（#if 0 块里的旧行不报）。 */
                if(!strcmp(d,"embed"))
                    cx_errorf("%s:%d: fatal error: #embed is not supported by trirv_cc (C23 7.6)\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE);
                else if(!strcmp(d,"include_next"))
                    cx_errorf("%s:%d: fatal error: #include_next is not supported by trirv_cc"
                            " (header search chain is not modelled)\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE);
                else
                    cx_errorf("%s:%d: fatal error: invalid preprocessing directive '#%s'\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,d);
                goto skip;   /* S4：未知指令整行跳过 */
            }
skip:       /* S4：出错的指令到此，按行尾收场 */
            if(!*p && !ln) break;
            continue;
        }
        /* 函数式宏调用可以跨行（C11 6.10.3.1：调用的实参由其后的预处理记号组成）。两种情形把后续逻辑行
         * 接上（以空格相连）：本行在字符串/字符字面量之外左括号多于右括号——接到配平为止；本行末尾是
         * 函数式宏名——下一行以 `(` 开头才接（`SQ` 换行 `(8)`）。遇到指令行即停（实参里夹指令行的写法
         * 仍不支持——调用不配平、不展开，照旧响亮失败）。
         * 此前按逻辑行孤立展开：`F(1,` 换行 `2)` 里的 F 不展开，被当成函数指针，到链接期才报
         * undefined reference。接进来的物理行在行尾补回等量换行，其后的诊断行号不变。 */
        int extra=0;
        if(active&&*q!='#'){
            int open=pp_paren_delta(line);
            for(;;){
                if(open<=0&&!pp_tail_funclike(line,ln)) break;
                if(!*p) break;
                int c2=8192; char *l2=malloc((size_t)c2);
                if(!l2){ fprintf(stderr,"oom\n"); exit(1); }
                const char *p2=p; int ph2=pp_read_line(&p2,&l2,&c2);
                const char *q2=l2; while(*q2==' '||*q2=='\t')q2++;
                if(*q2=='#'||(open<=0&&*q2!='(')){ free(l2); break; }
                p=p2; PP.PP_LINE+=ph2; extra+=ph2;
                open+=pp_paren_delta(l2);
                int need=ln+1+(int)strlen(l2)+1;
                while(need>lcap){ lcap*=2; line=realloc(line,(size_t)lcap); }
                line[ln++]=' '; strcpy(line+ln,l2); ln=(int)strlen(line);
                free(l2);
            }
        }
        if(active){
            pp_expand(line,0,&PP.PP_OUT,&PP.out_n,&PP.PP_CAP);
        }
        pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,'\n');
        while(extra>0){ pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,'\n'); extra--; }
        if(!*p&&!ln) break;
    }
    free(line);
}
static PMacro *pp_new_macro(const char *name, const char *body){
    if(PP.NPMAC>=PP.CAPPMAC){
        PP.CAPPMAC=PP.CAPPMAC?PP.CAPPMAC*2:512;
        PP.PMACROS=realloc(PP.PMACROS,(size_t)PP.CAPPMAC*sizeof(PMacro));
        if(!PP.PMACROS){ fprintf(stderr,"oom\n"); exit(1); }
    }
    PMacro *m=&PP.PMACROS[PP.NPMAC++];
    memset(m,0,sizeof(*m));
    m->name=pp_strdup(name); m->body=pp_strdup(body);
    return m;
}
static void pp_builtin(void){
    pp_new_macro("NULL","0");
    pp_new_macro("size_t","unsigned");
    pp_new_macro("true","1");
    pp_new_macro("false","0");
    pp_new_macro("__TRIRV__","1");
    /* C11/C23 关键字的标准头等价物（与 <stdbool.h>/<stdalign.h>/<stddef.h> 一致；
     * 2026-12-05）：C23 起这些是关键字，但其在 <stdbool.h> 等头里的宏形态不变。
     * nullptr = void* 0（sizeof(nullptr)==指针宽 9；可比较、可判真）。 */
    pp_new_macro("static_assert","_Static_assert");
    pp_new_macro("alignof","_Alignof");
    pp_new_macro("alignas","_Alignas");   /* C23 <stdalign.h> 等价物；不带头的 alignas(16) */
    pp_new_macro("nullptr","((void*)0)");
    pp_new_macro("nullptr_t","void*");
    pp_new_macro("thread_local","_Thread_local");
    /* 标准版本与能力宏（2026-12-05）：此前一个都没定义——`#if __STDC_VERSION__ >= 201112L`
     * 一律走假分支，C11/C23 头文件里的对应代码路径从未被走到。按 C23 口径声明；
     * 明确不具备的能力用 NO_* 宏如实标出（_Atomic：非目标；线程：VM 单线程）。
     * 不声明 __STDC_IEC_559__（无浮点后端）、不声明 __STDC_NO_VLA__（VLA 已支持）。 */
    pp_new_macro("__STDC__","1");
    pp_new_macro("__STDC_VERSION__","202311L");
    pp_new_macro("__STDC_HOSTED__","1");
    pp_new_macro("__STDC_NO_ATOMICS__","1");
    pp_new_macro("__STDC_NO_THREADS__","1");
}
static char* pp_file(const char*path){
    char*src=pp_readfile(path);
    if(!src){ fprintf(stderr,"cannot read %s\n",path); exit(1); }
    char*dir=pp_dirname(path);
    PP.PP_OUT=NULL; PP.out_n=0; PP.PP_CAP=0; pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,0); PP.out_n=0;
    pp_builtin();
    PP.PP_FILE=path; PP.PP_LINE=0;
    pp_process(src,dir,0);
    if(getenv("TRV_PP_DUMP")) fprintf(stderr,"[PP]%s[/PP]\n",PP.PP_OUT);
    free(src); free(dir);
    return PP.PP_OUT;
}
static void pp_reset(void){
    for(int i=0;i<PP.NPMAC;i++){ free(PP.PMACROS[i].name); free(PP.PMACROS[i].body);
        for(int k=0;k<PP.PMACROS[i].nparams;k++) free(PP.PMACROS[i].params[k]); }
    PP.NPMAC=0;
}
/* W5.1b-3 T1：预处理完成、源文本已拼成 src 后，宏状态不再被词法/语法/代码生成读取。
 * 提前释放宏体（每宏 4,096 初容）/宏表/宏名与 -I 目录，给 parse 期复用。 */
static void pp_free_state(void){
    pp_reset();
    free(PP.PMACROS); PP.PMACROS=NULL; PP.CAPPMAC=0;
    for(int i=0;i<PP.NPPINC;i++){ free(PP.PP_INC[i]); PP.PP_INC[i]=NULL; }
    PP.NPPINC=0;
    PP.PP_OUT=NULL; PP.out_n=0; PP.PP_CAP=0;
}

/* 2026-12-05 省堆：标识符/运算符文本驻留。词法器原先每出一个 token 就 malloc 一份
   文本，且从不释放（AST 节点、符号表按指针引用名字，没有任何 free(n->s)）——
   自编译约 6.2 万个小块，guest 上每块连头 27 tryte，共约 1.7M。驻留后同文本共享
   一份，读侧（strcmp/strlen）不变，也不依赖指针序。表在堆上（不占静态数据区），
   开放寻址，装填过 7 成即翻倍；下标取模，不假设表长是 2 的幂。 */
/* 乘加散列（不用 FNV-1a 的 ^：实现标准锁禁用二元位运算，见 tests/selfhost_std_lock.py
 * E 条）。乘子与 2^32、3^45 都互素，逐字符可逆；散列值只在本次进程内使用。 */
static unsigned str_hash(const char*s,int len){
    unsigned h=2166136261u;
    for(int i=0;i<len;i++) h=h*16777619u+(unsigned char)s[i];
    return h;
}
static void stab_grow(void){
    unsigned nc=LEX.STABC*2+1, i, j;
    char **nt=calloc(nc,sizeof(char*));
    if(!nt){ fprintf(stderr,"trirv_cc: out of memory（str_intern）\n"); exit(125); }
    for(i=0;i<LEX.STABC;i++) if(LEX.STAB[i]){
        j=str_hash(LEX.STAB[i],(int)strlen(LEX.STAB[i]))%nc;
        while(nt[j]) if(++j==nc) j=0;
        nt[j]=LEX.STAB[i];
    }
    free(LEX.STAB); LEX.STAB=nt; LEX.STABC=nc;
}
static char*str_intern(const char*s,int len){
    unsigned h, i;
    if(!LEX.STAB){
        LEX.STABC=6561; LEX.STAB=calloc(LEX.STABC,sizeof(char*)); LEX.STABN=0;   /* 6561 = 3^8 */
        if(!LEX.STAB){ fprintf(stderr,"trirv_cc: out of memory（str_intern）\n"); exit(125); }
    }
    if((LEX.STABN+1)*10>LEX.STABC*7) stab_grow();
    h=str_hash(s,len); i=h%LEX.STABC;
    while(LEX.STAB[i]){
        if(!strncmp(LEX.STAB[i],s,(size_t)len)&&!LEX.STAB[i][len]) return LEX.STAB[i];
        if(++i==LEX.STABC) i=0;
    }
    { char*d=malloc((size_t)len+1); memcpy(d,s,(size_t)len); d[len]=0;
      if(!d){ fprintf(stderr,"trirv_cc: out of memory（str_intern）\n"); exit(125); }
      LEX.STAB[i]=d; LEX.STABN++; return d; }
}
/* 驻留池只查不插：s 已在池里就返回池里那份，否则 NULL（不往池里添临时串）。
 * 布局表整数键的查找用：调用方传来的类型串多半是标量/指针/数组，查不到即罢。 */
static char*str_pool_find(const char*s,int len){
    unsigned h, i;
    if(!LEX.STAB||!s||len<0) return NULL;
    h=str_hash(s,len); i=h%LEX.STABC;
    while(LEX.STAB[i]){
        if(!strncmp(LEX.STAB[i],s,(size_t)len)&&!LEX.STAB[i][len]) return LEX.STAB[i];
        if(++i==LEX.STABC) i=0;
    }
    return NULL;
}

/* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3 */
/* 目标语言侧的临时浮点拦截——全部拦截点的唯一出口（grep 本标记即得全部调用点）：
 *   词法层：浮点字面量两处；
 *   语义层（2026-12-06 用户拍板，取代同日初版「parse_type 见类型名就拒」）：浮点算术 / 比较 / 真值 /
 *   整浮转换，见下文 fsem 一族。放行的是「同类型 9-tryte 载体搬运」——声明、原型、指针、sizeof、
 *   va_arg、同类型赋值/传参/返回；guest libc 的浮点接口单元（ecvt/fcvt/gcvt 的 double 形参 = TF45
 *   raw 载体）靠它原生编译，不再经 long long 载体副本。
 * trirv_cc 还没有浮点后端：double / float 目前退化成 9-tryte 整数。带字面量或做运算的程序一旦编过
 * 就是静默算错——`double a = 1, b = 2; a / b` 宿主 0.5、guest 0，`(double)1 / 2` 同理。这是**目标语言
 * 的临时缺口**，不是能力口径：TF45（VM 硬件 F 扩展，独立浮点寄存器堆）排在里程碑 M3 之后接入
 * trirv_cc；接通并通过 tri-tcc / VM 浮点对拍后，走 ADR-45 修订一次性拆除本函数与全部调用点。
 * 豁免：P5 `_Complex float` / `_Complex double`（含 long double 拼写）落 pair 结构体，不经过这里。 */
/* U1-1：十进制文本→TF45 raw 三进制原生解析（定义在 TriBn 设施后；词法层在此前向声明）。 */
static tri_uw trv_dec_to_tf45(const char *s,int len);
/* B4.5-0′（DEF-FPARSE-01）：解析失败必须响亮。trv_dec_to_tf45 置 trv_fparse_err 后返回 0，
 * 词法层两处调用点据此报错并压 TK_ERR。内核 trv_declit.c 只有内部错（容量 / 循环上限 /
 * 除法不变量——按定容推导正常输入到不了），没有位数上限，不再有任何静默形态。 */
static int trv_fparse_err;
static void fparse_diag(int line,const char *lit,int len);
/* U1-1：浮点字面量标记——写入 Token/Node.s（原存整型后缀），供 expr_type_calc/fsem 识别。
 * 用 "F" 单字符；整型后缀 L/LL/U 不与此冲突（大小写敏感，只有字面量为浮点时写此标记）。 */
#define TRV_FLT_MARK "F"

/* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3（函数定义；U1-1 后仅 hex 字面量与语义层调用） */
static void float_guard(int line, const char *kind, const char *name, int namelen, const char *extra){
    if(namelen<0) namelen=(int)strlen(name);
    if(!extra) extra="";
    cx_errorf("L%d: error: floating-point %s '%.*s'%s is not supported yet: trirv_cc has no"
            " floating-point backend (TRV-TEMP-FLOAT-GUARD; the TF45 backend is scheduled after"
            " milestone M3 - see docs/DECISIONS.md ADR-45)\n",line,kind,namelen,name,extra);
}

/* DEF-LEX-ESCAPE-01（#107，2026-12-21）：字面量里的转义序列。*pp 指向反斜杠；返回解出的字节值（0..255），
 * *pp 停在转义序列的最后一个字符上（调用方照旧 p++ 越过它）。简单转义 a b f n r t v 与 ?、"、八进制（至多 3 位）、
 * \x（其后全部十六进制位）；此外一律取该字符本身（反斜杠、单引号，以及宿主会告警的未知转义）。多出的位按字节截断。
 * 此前字符串字面量只认 n t r 0、字符字面量多认反斜杠与单引号："\x41" 读成 x 4 1、'\a' 读成 a——两条编译路径同错、无诊断。 */
static int lex_escape(const char **pp){
    const char *p=*pp+1;
    int c=(unsigned char)*p, v=0, k, d;
    *pp=p;
    switch(c){
    case 'a': return '\a';
    case 'b': return '\b';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'v': return '\v';
    case '?': return '?';
    case '"': return '"';
    case 'x':
        for(p++;;p++){
            d=(unsigned char)*p;
            if(d>='0'&&d<='9') d=d-'0';
            else if(d>='a'&&d<='f') d=d-'a'+10;
            else if(d>='A'&&d<='F') d=d-'A'+10;
            else break;
            v=(v*16+d)%256u;                 /* 按字节截断用取模不用 &：本征方言里 & 逐 trit 取 min（2026-12-21 实测 &0xff 让 guest 上的 "\x41" 解成 9） */
        }
        if(p==*pp+1) return 'x';             /* \x 后没有十六进制位：沿用原行为，取字符 x */
        *pp=p-1;
        return v;
    default:
        if(c>='0'&&c<='7'){
            for(k=0;k<3&&*p>='0'&&*p<='7';p++,k++) v=v*8+(*p-'0');
            *pp=p-1;
            return v%256u;
        }
        return c;                            /* 反斜杠、单引号与未知转义：取该字符本身 */
    }
}

static void lex(const char*src){
    LEX.P=src; LEX.LEX_DONE=0; LEX.LEXLINE=1; LEX.LEX_BAD=0; CX.err_bad=0;   /* 词法层按行记账：预处理层的错误不带到词法 */
#ifdef __TRIRV__
    LEX.LITLIM=TRI_UMAX;                     /* guest 的 3^45 会回绕，直接取全 trit 2 */
#else
    { tri_uw litlim=1; for(int i=0;i<45;i++) litlim*=3; LEX.LITLIM=litlim-1; }   /* 宿主精确容纳 3^45 */
#endif
}
static void lex_more(int need){
    const char*p=LEX.P;
    tri_uw litlim=LEX.LITLIM;
    int saved_bad;
    if(LEX.LEX_DONE) return;
    saved_bad=CX.err_bad; CX.err_bad=LEX.LEX_BAD;   /* W5.1：lexer 与 parser 共用 cx_errorf，但错误行状态各管各 */
    while((need<0||LEX.NTOK<need)&&*p){
        if(*p=='\n'){ LEX.LEXLINE++; LEX.LEX_BAD=0; CX.err_bad=0; p++; continue; }   /* 每行报第一条，其余视为级联 */
        if(isspace((unsigned char)*p)){p++;continue;}
        if(p[0]=='/'&&p[1]=='/'){ while(*p&&*p!='\n')p++; continue; }
        if(p[0]=='/'&&p[1]=='*'){ p+=2; while(*p&&!(p[0]=='*'&&p[1]=='/')){ if(*p=='\n')LEX.LEXLINE++; p++; }
            if(!*p){ fprintf(stderr,"unterminated block comment\n"); exit(1); }  /* 0.1.1c F8b */
            p+=2; continue; }
        if(*p=='#'){                                        /* 行指令（2026-11-22 A6）：
               #pragma weak a = b —— 弱别名（a 引用绑 b 的体，强定义可覆盖）；
               其余 # 行跳过（本编译器无预处理指令集） */
            p++;
            while(*p==' ')p++;
            if(isdigit((unsigned char)*p)){
                /* 行标记 `# N`：pp 把 #line N 转写成这一行（GCC 风格）。其后第一条物理行是第 N 行——
                 * 先置 N-1，本行末尾的换行再 +1。 */
                long long n=0;
                while(isdigit((unsigned char)*p)){ n=n*10+(*p-'0'); p++; }
                if(n>0&&n<=2000000000) LEX.LEXLINE=(int)n-1;
                while(*p&&*p!='\n')p++;
                continue;
            }
            if(!strncmp(p,"pragma",6)&&!isalnum((unsigned char)p[6])&&p[6]!='_'){ p+=6;
                while(*p==' ')p++;
                if(!strncmp(p,"weak",4)&&!isalnum((unsigned char)p[4])&&p[4]!='_'){ p+=4;
                    while(*p==' ')p++;
                    char a[128]={0},b[128]={0};
                    int k=0; while(*p&&!isspace((unsigned char)*p)&&*p!='='&&k<127) a[k++]=*p++;
                    a[k]=0; while(*p==' ')p++;
                    if(*p=='='){ p++; while(*p==' ')p++;
                        k=0; while(*p&&!isspace((unsigned char)*p)&&k<127) b[k++]=*p++;
                        b[k]=0;
                        if(b[0]) alias_add(a,b);
                    } else {
                        /* 无目标形态 = 弱全局（A6 顺延）：同名强定义让位之 */
                        weakg_add(a);
                        if(getenv("TRV_ASM_DEBUG")) fprintf(stderr,"[weakg] %s\n",a);
                    }
                }
            }
            while(*p&&*p!='\n')p++;
            continue;
        }
        Token t={0};
        if(isdigit((unsigned char)*p)){
            /* 45-trit 字面量用 tri_wide 暂存，但每次乘加先按目标字值域做预检。
             * host 的 __int128 在 39 位十进制数处也会回绕；guest 的 3^45 在 long 里回绕成 0，
             * 两边都不能先累加再比较。litlim 在 lex 入口精确算为 3^45-1。 */
            tri_wide v=0; int ovf=0; int base=10;
            const char*num_start=p;                  /* 字面量首字符（诊断文本锚） */
            if(p[0]=='0'&&(p[1]=='x'||p[1]=='X')){ base=16; p+=2; }
            /* C23 二进制字面量 0b/0B（2026-12-05）：值是二进制位型，但在三值目标
             * 里按普通整数值（3^45 域内）落位——与 0x 十六进制同一处理口径。 */
            else if(p[0]=='0'&&(p[1]=='b'||p[1]=='B')
                    && (p[2]=='0'||p[2]=='1'||p[2]=='\'')){ base=2; p+=2; }
            /* C89 八进制字面量：前导 0 后紧跟 0-7 才切八进制（单独的 `0` 不切）。
             * 2026-12-05 补：此前 0755 被按十进制 755 处理（静默错值）。 */
            else if(p[0]=='0' && p[1]>='0' && p[1]<='7'){ base=8; p+=1; }
            const char*end=p; const char* lit_start=p;   /* C1 报错文本锚 */
            for(;;){
                /* C23 数字分隔符 '：两个数字/字母之间跳过（首尾不允许——下面 d<0 即断） */
                if(*end=='\'' && end[1] && (isalnum((unsigned char)end[1]))){
                    const char*pre=end-1;
                    if(pre>=lit_start && isalnum((unsigned char)*pre)){ end++; continue; }
                }
                int d=-1;
                char ch=*end;
                if(ch>='0'&&ch<='9') d=ch-'0';
                else if(ch>='a'&&ch<='f') d=ch-'a'+10;
                else if(ch>='A'&&ch<='F') d=ch-'A'+10;
                if(d<0||d>=base) break;
                {   tri_uw uv=(tri_uw)v, ud=(tri_uw)d, ub=(tri_uw)base;
                    if(uv > (litlim-ud)/ub){ ovf=1; }
                    else if(!ovf) v=(tri_wide)(uv*ub+ud); }
                end++;
            }
            /* 浮点字面量：词法层识别，经 float_guard 统一拒绝（TRV-TEMP-FLOAT-GUARD）。
             * trirv_cc **没有 F 后端**——VM 的 F 扩展（FADD/FLW/FCVT…）目前只有 tri-tcc 第二列在用。
             * 此前 `1.5` 被切成 `1 . 5`、`1e5` 被切成 `1 e5`，报的是莫名其妙的 parse 错误。
             * 2026-12-05 首版只认「点后带数字」与指数两种形态，`1.` 报 expect ';' got 'return'、
             * `1f` 报 expect ';' got 'f'——响亮失败但不知所云；2026-12-06 补齐这两种形态。
             * 十进制小数 / 指数 / f 后缀、十六进制浮点均覆盖。`1L` 是长整型字面量，不拦。 */
            {   const char*f=end; int isflt=0;
                /* `1.`：点后没有数字也是浮点字面量（点后再跟 `.` 的不算，如 GNU case 区间 `1 ... 5`） */
                if(*f=='.'){ const char*g=f+1; while(*g>='0'&&*g<='9')g++; if(g>f+1||f[1]!='.') isflt=1; f=g; }
                if((base==10&&(*f=='e'||*f=='E'))||(base==16&&(*f=='p'||*f=='P'))){
                    const char*g=f+1; if(*g=='+'||*g=='-')g++; if(*g>='0'&&*g<='9') isflt=1;
                }
                /* `1f` / `1F`：只有 f/F 后缀、无小数点与指数。十六进制的 f 是数字位，扫描已吃掉。 */
                if(!isflt&&base!=16&&(*f=='f'||*f=='F')&&!isidc((unsigned char)f[1])) isflt=1;
                if(isflt){
                    const char*g=end;                 /* 小数部分、指数、后缀 f/F/l/L */
                    if(*g=='.'){ g++; while((*g>='0'&&*g<='9')||(*g=='\''&&g[1]>='0'&&g[1]<='9'))g++; }
                    if(*g=='e'||*g=='E'||*g=='p'||*g=='P'){ g++; if(*g=='+'||*g=='-')g++;
                        while((*g>='0'&&*g<='9')||(*g=='\''&&g[1]>='0'&&g[1]<='9'))g++; }
                    if(*g=='f'||*g=='F'||*g=='l'||*g=='L') g++;
                    /* U1-1 解封十进制形态：三进制原生解析，文本→TF45 raw 入 numw，s 挂浮点标记。
                     * 十六进制浮点（0x1p3）语义不同（p 是 2 的幂，非 10 的幂），本解析器按十进制字符
                     * 走位会静默错编（格式相同≠字段语义相同）——保持 float_guard 拒绝，留给 U3 按
                     * C23 hex-float 语义单独实现。 */
                    /* TRV-TEMP-FLOAT-GUARD: hex 浮点字面量（0x1p3）暂拒，留给 U3 */
                    if(base==16){ float_guard(LEX.LEXLINE,"literal",num_start,(int)(g-num_start),NULL);
                        t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=g; continue; }
                    /* U1-1：字面量本身携带浮点类型，必须置 FLOAT_SEEN 让 fsem 语义走查覆盖
                     * 「只有浮点字面量、无浮点类型名」的程序（如 int x = 1.5 的整浮转换拦截）。 */
                    LEX.FLOAT_SEEN=1;
                    { char*ff=malloc((size_t)(g-num_start)+1); memcpy(ff,num_start,(size_t)(g-num_start)); ff[g-num_start]=0;
                      t.numw=trv_dec_to_tf45(ff,(int)(g-num_start)); free(ff); }
                    if(trv_fparse_err){ fparse_diag(LEX.LEXLINE,num_start,(int)(g-num_start));
                        t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=g; continue; }
                    t.s=TRV_FLT_MARK; t.kind=TK_NUM; tok_push(t); p=g; continue;
                }
            }
            /* C 整型后缀 U/L/LL（宿主源码与自举互编都要）。2026-12-05：后缀串记入
             * t.s（TK_NUM 的 s 此前恒 NULL）——供 _Generic/typeof 区分 int/long/long long。 */
            { const char*suf=end; while(*end=='u'||*end=='U'||*end=='l'||*end=='L') end++;
              if(end>suf){ char*ss=malloc((size_t)(end-suf)+1); memcpy(ss,suf,(size_t)(end-suf)); ss[end-suf]=0; t.s=ss; } }
            {   /* 0.1.1a C1：字面量全程由每次乘加前的 litlim 守卫检查。
                 * host 分支保留这条最终比较作防御；溢出标记必须一起检查，不能让累加回绕逃过它。 */
#ifdef __TRIRV__
                if(ovf){ cx_errorf(
                    "literal overflow: %.*s exceeds 45-trit word (3^45)\n",
                    (int)(end-lit_start), lit_start); }
#else
                tri_wide lim=1; for(int i=0;i<45;i++) lim*=3;
                if(ovf||v>=lim){ cx_errorf(
                    "literal overflow: %.*s exceeds 45-trit word (3^45)\n",
                    (int)(end-lit_start), lit_start); }
#endif
            }
            t.kind=TK_NUM; t.numw=v; tok_push(t); p=end; continue;
        }
        if(*p=='"'){
            /* 0.1.21 根修：字面量缓冲原为 malloc(1024) 无界写入——>1KB 的
               字符串直接踩坏堆（20KB 字面量 stage0 rc=133、stage1 静默
               损坏实证）。改为倍增扩容 + 1 MiB 帽，超帽诚实报错。
               帽用十进制：本征方言里 1<<20 是 3^20（×3^k），不是 2^20。 */
            p++; int scap=1024; char *sbuf=malloc(scap); int sn=0;
            while(*p&&*p!='"'){
                char c;
                if(*p=='\\'&&p[1]){ c=(char)lex_escape(&p); p++; }   /* DEF-LEX-ESCAPE-01：与字符字面量共用解码 */
                else c=*p++;
                if(sn+1>=scap){
                    if(scap>=1048576){ fprintf(stderr,"string literal too long (>1 MiB)\n"); exit(1); }
                    scap*=2; sbuf=realloc(sbuf,(size_t)scap);
                }
                sbuf[sn++]=c;
            }
            if(*p)p++;
            if(sn+1>=scap){ scap*=2; sbuf=realloc(sbuf,(size_t)scap); }
            sbuf[sn++]='\0';
            /* 2026-12-05 省堆：收到实际长度。1024 的起步容量对短串是纯浪费——
               自编译 2,228 条字面量常驻 2.28M tryte，而请求字节合计不到 0.2M。
               缓冲此后只读（拼接字面量另开新缓冲），长度就是 slen（含结尾 NUL）。 */
            sbuf=realloc(sbuf,(size_t)sn);
            t.kind=TK_STR; t.s=sbuf; t.slen=sn; tok_push(t); continue;
        }
        if(*p=='\''){
            p++; char c=*p;
            if(c=='\\'&&p[1]) c=(char)lex_escape(&p);            /* DEF-LEX-ESCAPE-01：与字符串字面量共用解码 */
            t.kind=TK_NUM; t.numw=(tri_wide)(unsigned char)c; tok_push(t);
            p++; if(*p=='\'')p++; continue;
        }
        if(isid0((unsigned char)*p)){
            const char*q=p; while(isidc((unsigned char)*q))q++;
            int len=q-p; char*s=str_intern(p,len);
            if((*q=='"'||*q=='\'')&&(!strcmp(s,"L")||!strcmp(s,"u")||!strcmp(s,"U")||!strcmp(s,"u8"))){
                /* L"x" / u"x" / U"x" / u8"x"（及字符形式）：无宽字符运行时（libc 缺口清单里的
                 * wchar 项）。此前拆成标识符 + 字符串，报 "expect ';' got 'string literal'"。 */
                cx_errorf("L%d: error: %s string literals are not supported by trirv_cc"
                        " (no wide/char16_t/char32_t/char8_t runtime)\n",LEX.LEXLINE,s); t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=q; continue;
            }
            t.s=s; t.kind=is_kw(s)?TK_KW:TK_ID; tok_push(t); p=q; continue;
        }
        if(*p=='\\'){
            fprintf(stderr,"L%d: error: universal character names (\\u, \\U) in identifiers are not supported\n",
                    LEX.LEXLINE);
            exit(1);
        }
        if(*p=='.'&&p[1]>='0'&&p[1]<='9'){
            /* 无整数部分的浮点字面量（.5 / .5e3）：U1-1 解封，三进制原生解析 */
            const char*g=p+1; while(*g>='0'&&*g<='9')g++;
            if(*g=='e'||*g=='E'){ g++; if(*g=='+'||*g=='-')g++; while(*g>='0'&&*g<='9')g++; }
            if(*g=='f'||*g=='F'||*g=='l'||*g=='L') g++;
            LEX.FLOAT_SEEN=1;   /* U1-1：同上，字面量浮点类型触发 fsem 语义走查 */
            { char*ff=malloc((size_t)(g-p)+1); memcpy(ff,p,(size_t)(g-p)); ff[g-p]=0;
              t.numw=trv_dec_to_tf45(ff,(int)(g-p)); free(ff); }
            if(trv_fparse_err){ fparse_diag(LEX.LEXLINE,p,(int)(g-p));
                t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=g; continue; }
            t.s=TRV_FLT_MARK; t.kind=TK_NUM; tok_push(t); p=g; continue;
        }
        /* 多字符运算符 */
        static const char*ops[]={"...","<<=",">>=","==","!=","<=",">=","&&","||","<<",">>","++","--","->",
            "*=","/=","%=","+=","-=","&=","^=","|=",NULL};
        int matched=0;
        for(int i=0;ops[i];i++){ int L=strlen(ops[i]);
            if(!strncmp(p,ops[i],L)){ t.kind=TK_OP; t.s=(char*)ops[i]; tok_push(t); p+=L; matched=1; break; }
        }
        if(matched) continue;
        { t.kind=TK_OP; t.s=str_intern(p,1); tok_push(t); p++; }
    }
    LEX.P=p; LEX.LEX_BAD=CX.err_bad; CX.err_bad=saved_bad;
    if(!*p){
        Token e={0}; e.kind=TK_EOF; e.s=""; tok_push(e);
        LEX.LEX_DONE=1;
    }
}

/* ===================== AST ===================== */
typedef enum {
    N_NUM,N_STR,N_VAR,N_BIN,N_UN,N_ASSIGN,N_CALL,N_INDEX,N_MEMBER,N_SIZEOF,
    N_PREINC,N_POSTINC,N_DEREF,N_ADDR,
    N_BLOCK,N_DECL,N_IF,N_WHILE,N_FOR,N_RETURN,N_EXPR,N_BREAK,N_CONT,
    N_FUNC,N_INITLIST,N_VASTART,N_VAARG,N_VAEND,N_DOWHILE,N_CAST,N_LABEL,N_GOTO,N_SWITCH,N_CASE,N_DEFAULT,N_COMPOUND,
    N_ERR,   /* S4：毒化表达式——出错处的占位；所在语句由语句循环丢弃，不进代码生成 */
    /* 不是语法种类：ast_release 的释放标记，借 k 保存（节点进了释放队列，种类就不会再被读）。
       此前借 sret_off 的 -2/-3；M2-1 起 sret_off 只在调用负载里，不是每个节点都有 */
    N_REL_QUEUED,N_REL_KEEP
} NodeKind;
typedef struct Node Node;
typedef struct HirlRec HirlRec;   /* RFC-M4-04：--hir 模块记录（定义在下方） */
/* M2-1（ADR-46）：Node 低频字段外移。自举输入上创建的 59,122 个节点里约 86% 是表达式
   （N_VAR 26.7% / N_NUM 10.4% / N_CALL 8.7%…），而声明、函数定义、列表、调用四类负载
   占 42 字中的 22 字——每个节点都背着用不到的字段。负载拆进按需挂载的辅助结构后，
   负载按种类在 nnew 里挂载；通用遍历器
   以负载指针是否为空来判断，不再依赖「calloc 清零、计数为 0」的巧合。
   M2-3b N0-b（2026-12-07）：数值槽 num 并入 numw，主 Node 为 22 字（guest 198 tryte）——
   自举输入上 72,608 个节点，省一个字就是 653,472 tryte。 */
typedef struct NodePreSlim NodePreSlim;
/* 瘦身前的 42 字布局：只作下面 _Static_assert 的参照，不实例化 */
struct NodePreSlim {
    NodeKind k;
    long long num;
    tri_wide numw;
    char *s;
    int slen;
    int straddr;
    int strsym;
    Node *l,*r,*e;
    Node *cond,*then,*els,*init,*step,*expr;
    Node *stmt;
    Node *fbody;
    Node **body;
    Node **args; int nargs;
    Node **items; int nitems;
    char **dnames; char **dtypes; Node **dinit; int ndecls;
    Type **dtypes_adt;
    Node ***dvla_dims; int *dvla_ndims;
    char **params; char **ptypes; int nparams;
    char *rettype; int variadic;
    int arrow;
    int deref;
    int sret_off;
    int argblk;
    int scope;
    int is_static;
    char **dgnames;
};
/* 四类负载：只挂在声明 / 函数定义 / 列表 / 调用节点上（见 Node 的 dx/fx/lx/cx） */
typedef struct NodeDeclExt {
    char **dnames; char **dtypes; Node **dinit; int ndecls;  /* decl（平行数组） */
    Type **dtypes_adt;                                  /* P1.5 */
    Node ***dvla_dims; int *dvla_ndims;                 /* P3 */
    char **dgnames;     /* 0.1.20：static 局部提升后的全局名（与 dnames 平行） */
    int is_static;      /* 0.1.20：局部声明带 static */
} NodeDeclExt;
typedef struct NodeFuncExt {
    char **params; char **ptypes; int nparams;  /* func */
    char *rettype; int variadic;
    Node *fbody;        /* 函数体(block) */
    int is_static;
    Type **ptypes_adt;  /* 各形参的语义类型（C1-2：按构造给出，按形参个数分配）；取不到的槽位为空 */
    Type *ret_adt;      /* M2-3a B2：返回类型的语义类型；返回函数指针且签名已知时是「指向函数的指针」 */
    Arena *ext_arena;   /* M3-04-3a-2：本函数体的 Node 负载专属 Arena（deferred 函数随之活到最终
                           lower）；lower_function_now 末尾 destroy 并置空。fx 本体在持久 EXT_POOL，
                           故这个指针本身跨函数存活。 */
} NodeFuncExt;
typedef struct NodeListExt {
    Node **items; int nitems;   /* 块语句数组 / initlist / switch 的 case 表 */
} NodeListExt;
typedef struct NodeCallExt {
    Node **args; int nargs;
    int sret_off;       /* 本调用点的 sret 返回缓冲在帧内的偏移；-1 = 不需要 */
    int argblk;         /* 0.1.18：调用嵌套深度→实参暂存块号（防嵌套调用互踩 ARG_OFF） */
    Type *fty;          /* M2-3a B2：被调的函数类型（带签名），sret_slot_walk 定下后缓存；NULL = 直接调用或未知 */
} NodeCallExt;
struct Node {
    NodeKind k;
    tri_wide numw;      /* 数值槽：N_NUM 的全精度字面量；其余种类借放行号 / 小整数（原 num 并入） */
    char *s;            /* 名称/运算符/成员名 */
    int slen;           /* TK_STR 字节长度 */
    int straddr;
    int strsym;         /* TK_STR 字符串符号序号 = STRSEG 下标（跨单元符号化）*/
    Node *l,*r,*e;      /* 二元左右 / 一元子 */
    Node *cond,*then,*els,*init,*step,*expr;
    Node *stmt;         /* while/for 单语句体 */
    int arrow;          /* member -> */
    int synth;          /* M3-3c：节点由编译器合成、不在源码语法树里（TEMP 的依据） */
    int scope;          /* 0.1.20：块作用域 id（collect_decls 分配；0=未分配/根） */
    /* 按需挂载的负载（M2-1）：N_DECL→dx、N_FUNC→fx、N_BLOCK/N_INITLIST/N_SWITCH→lx、
       N_CALL→cx（另有复合字面量借 cx 存匿名缓冲偏移）；其余种类恒为 NULL */
    NodeDeclExt *dx;
    NodeFuncExt *fx;
    NodeListExt *lx;
    NodeCallExt *cx;
    Type *ty;           /* B6 探针：AST 的权威类型 */
};
/* 相对大小锁（规则 F：只用 sizeof 与 0，不写平台绝对尺寸） */
_Static_assert(sizeof(NodeDeclExt) <= sizeof(Node), "声明负载不得大于主 Node");
_Static_assert(sizeof(NodeFuncExt) <= sizeof(Node), "函数负载不得大于主 Node");
_Static_assert(sizeof(NodeListExt) <= sizeof(Node), "列表负载不得大于主 Node");
_Static_assert(sizeof(NodeCallExt) <= sizeof(Node), "调用负载不得大于主 Node");
_Static_assert(sizeof(Node) < sizeof(NodePreSlim), "主 Node 必须小于瘦身前布局");
_Static_assert(sizeof(Node) + sizeof(NodeDeclExt) <= sizeof(NodePreSlim),
               "最重的一种节点（声明：主+负载）不得超过瘦身前的单个节点");
/* Node 负载的全文件持久池：负载随节点创建、整次编译存活、不单独释放；
   ast_release 回收的是节点本体与负载里的动态数组。 */
#define VMT_MAXD 8
typedef struct { Node *fn; int idx; int ndims; int elem;
                 Node *dim[VMT_MAXD]; long long stat[VMT_MAXD]; } VmtEntry;
/* 类型：返回 malloc 的字符串, 如 "int","char*","int[3]","struct Foo" */
/* typedef 名 -> 原类型字符串。C 子集：typedef 只做纯别名（无指针/数组组合声明）。
 * adt（M2-3a B1）：别名登记的函数类型（typedef int F(int);）——此时 real 只能给布局（返回类型的串），
 * 语义类型必须是 TY_FUNC，`F *p` 才知道 p 指向的是函数。其余别名为 NULL（用到时经桥接按 real 取）。 */
/* ladt（M2-3b C1）：别名的布局类型——real 由它打印（函数指针别名记 "int*"、函数类型别名记返回类型），
 * 别名说明符的类型串从它来，不再拼串。
 * B7-d：块级（B7-c）与文件级 typedef 全部走统一表 SK_TYPEDEF——块级条目 depth≥0（sym_close 截断），
 * 文件级条目 depth<0（永不截断）；查找两段式保序：块级反向（最内层先）→ 文件级正序（先来者先命中）。 */
/* 解析期类型可见性表（2026-12-05，C11 _Generic / typeof 的正确性前提）：
 * 局部变量与形参的类型要到 gen 期 collect_decls 才进 LOC 表——解析期 expr_type_adt
 * 对它们查不到类型而回落成 int，`_Generic(c, char: 1, int: 2)` 会静默选错支。
 * 本表按块深度栈式登记 {名字, 类型串}；expr_type_adt 的 N_VAR 分支在 findloc/global
 * 都未命中时查这里。类型串指向声明处的 dtypes/dnames（AST 存活期内有效）。 */

/* ---- B7：统一作用域符号表（六张解析期平表逐张迁入；每迁一张跑差分恒等，全迁完删旧表）----
 * 条目（SymEnt）单数组按时间序追加；查找按种类过滤（反向扫描 = 各原平表的同序）。
 * 作用域栈记每层进层时的 NSE 基线，sym_close 截断——与原 depth+pop 弹出等价，
 * 堆上无每层分配、无零散小块。条目负载未用字段恒 NULL/0。 */
#define SK_VAR     1   /* 变量/形参（原 PTYPES） */
#define SK_TYPEDEF 2   /* typedef 别名（原 LTDEFS + TYPEDEFS） */
#define SK_TAG     3   /* struct/union/enum 标签（原 TAGS） */
#define SK_CEXPR   4   /* constexpr 对象值（原 CEX） */
#define SK_ENUMC   5   /* 枚举常量（原 LEX.ENUMC；迁入起获得块作用域） */
typedef struct SymEnt {
    const char *name; int kind; int depth;
    Type *adt; Type *ladt;                      /* VAR / TYPEDEF 负载（M3-3b B3-c：类型串负载退役，别名与形参只存语义类型） */
    const char *uname; int ukind; int udef;     /* TAG 负载：类型串名 / 种类 / 已见定义体 */
    tri_wide val;                               /* CEXPR / ENUMC 负载 */
} SymEnt;
/* 标签命名空间（C11 6.7.2.3；2026-12-05）：struct/union/enum 的标签**共用**一个命名空间，
 * 类型的身份 = （作用域, 标签）。此前只有无作用域的 STRUCTS 平表：struct X 与 union X 被
 * 当成两个类型静默接受、同一标签重复定义无诊断、块内同名标签遮蔽外层时按名查布局会拿错
 * （clang 与 tri-tcc 均对前者报错；三列差分同源探针挖出）。
 * B7-d 迁入统一表（SK_TAG）：负载挂 SymEnt（uname/ukind/udef），depth = NSCOPE−1，
 * 出块由 sym_close 截断。kind：0=struct 1=union 2=enum；udef=已见到定义体。
 * uname = 类型串里用的名字（"struct <uname>"）：文件作用域就是标签本身；块作用域加 "@序号"
 * 后缀保证唯一——类型串不带作用域，gen 期按名查布局/成员，必须能区分遮蔽的同名标签。
 * '@' 不可能出现在源码标识符里，不会与真名冲突。tag_* 的下标 API 保持：SE 只追加、
 * 截断只砍尾部，活条目的下标在扩容（搬移内容）后不变。 */
/* Member / StructDef（2026-12-05 定义前移：指定初始化器脱糖在解析期就要按成员定位） */
typedef struct { char*name; char*ty; int off; Type *adt; int anon; } Member;
/* aln：聚合体的对齐要求（= 成员最大槽对齐；_Alignas 可抬高，2026-12-05）；
 * is_union：union 布局（全体成员偏移 0，尺寸=最大成员按 aln 圆整）。 */
typedef struct { char*name; int size; Member*m; int nm, cap; int aln; int is_union; int layout_fix;
                  int *anon_off; int nanon; Type *adt;
                  Type **anon_adt; const char*ikey; } StructDef;   /* adt（C2-a）：登记进
    Type ADT 的那份语义类型（struct_type_of 置位）——struct_of 按指针恒等反查布局；手工登记的
    哨兵（__trv_complex）与导入不透明聚合体恒 NULL。
    ikey（M3-3b B1）：布局表的整数键——规范类型串（"struct <uname>" / "union <uname>"）在
    驻留池里的那份指针，登记时置位；struct_find 只比指针，不解析、不比较类型串。
    anon_adt（M3-3b B2）：各匿名成员组的语义类型，与 anon_off 平行——初始化按槽展开时，匿名槽的
    类型是匿名聚合体本身，不是被注入外层表的首成员（此前只有类型串知道这件事）。 */
/* ---- 指定初始化器（C99 6.7.9；2026-12-05）----
 * `.成员 = v` / `[下标] = v` 及链式 `.a.b[2] = v`。解析期**脱糖成位置列表**
 * （空洞补 0），四个消费方（局部声明 / 全局初值编码 / 复合字面量 / 数组尺寸推断）
 * 保持不动。链式设计器从内向外包成"单元素带标记列表"：
 *   .a.b[2] = e  ≡  { .a = { .b = { [2] = e } } }
 * 每层包装在 DESG 侧表登记其设计器（不给 Node 加字段）。类型上下文 INIT_TY
 * 自上而下传递——`struct Q q = { .p = { .y = 1 } }` 的内层列表按成员 p 的类型脱糖。
 * C 语义：带设计器的项把"游标"移到设计位置，其后的位置项从下一位置顺延。 */
typedef struct { Node *item; int is_member; const char *name; int index; int line; int used; } Desg;
/* volatile 形参侧表：不给 Node 加字段（自举 stage1 对结构布局/帧形状敏感）。 */
typedef struct { Node *fn; int idx; } VolParam;
/* 局部声明的 _Alignas 侧表（2026-12-05；与 VOLP 同法——不给 Node 加字段）：
 * 声明节点 + 声明符下标 → 原始对齐值。局部 static 提升为全局时由此取回。 */
typedef struct { Node *decl; int idx; int align; } AlignDecl;
/* ===================== 全局变量 =====================
 * 布局：全局区从 GBASE=200 起，按地址升序依次分配；字符串段（STRBASE）在
 * 全局扫描完成后从全局区末尾起分配 —— 所以顺序必须是：
 *   1) parse_program 收集全局声明（只记类型/初始化表达式，不编数据）
 *   2) main 里 assign_glob_addrs()：给每个全局分配地址 -> 得出全局区末尾
 *   3) STRBASE = 全局区末尾；assign_strings/register_strings 照常分配字符串
 *   4) gen_glob_data()：此时字符串地址已定，char* g="..." 的指针值可回填
 * 未初始化的全局也占地址（bss 语义），但不写 TRV1 段（内存镜像天然为 0）。
 */
typedef struct {
    char *name;
    char *ty;          /* "int" / "char[4]" / "int*" / "struct P" ... */
    Type *adt;         /* P1.5：同一类型的 Type ADT 视图 */
    int addr;          /* tryte 地址（数据段） */
    int size;          /* tryte 数 */
    Node *init;        /* 初始化表达式（编译期常量 / INITLIST / 字符串），NULL=零 */
    int strinit;       /* 1 = init 是 N_STR 且 ty 是指针：数据=字符串地址，延迟回填 */
    int weak;          /* A6 顺延：弱全局（#pragma weak 无目标）——合并时让位强定义 */
    int align;         /* _Alignas 原始值（0=无）；生效对齐见 assign_glob_addrs */
    unsigned char *data;   /* 最终数据（gen_glob_data 之后有效） */
    int ext_size;     /* TRVO 导入的显式尺寸（>0 时优先于 ty_bytes：struct 类型在导入单元未必可见，
                         按 ty 重新推导会塌成 9，与后续全局重叠——2026-12-05） */
} Global;
typedef struct { Global *sym; tri_wide v; } SVal;
/* 地址初值重定位（2026-12-05）：TRVO 的 GLOB hex 曾把导出时的绝对地址烘焙进数据，
 * 主单元布局一变（全局区更长的 main、或导入序不同）就成了垃圾指针——实测
 * `const char *g="…"` / `int *p=&x` / 成员与数组里的地址跨单元取回全 0。现在
 * init_encode 每写一个地址就记一笔（off = 对象内偏移），导出端写 RELOC 记录，
 * gen_glob_data 末尾（全局地址与 STRSEG_START 均已定）统一回填；主单元与导入单元
 * 走同一条路径。stridx>=0：目标是合并 STRSEG 的第 stridx 条字符串；否则是全局 gsym；
 * addend = 地址常量里的加数（arr+1、"…"+3）。gname/gsym 指向 Global.name（稳定）。
 * 导入来的记录 gname 是 strdup 的副本。 */
typedef struct { const char *gname; int off; int stridx; const char *gsym; long long addend; } TReloc;
/* ---- 初始化列表展开（C11 6.7.9；2026-12-05）----------------------------------------------
 * 把 {…} 展开成「叶子步骤」序列：每步是 (类型, 对象内偏移, 表达式)，表达式是标量、
 * char 数组的字符串，或值类型为聚合体的表达式（整体拷贝）。运行期（gen_init_*）与
 * 静态期（init_encode）共用这一份展开，两条路径不再各写一套而语义漂移。
 * 规则：带花括号的子列表 / 字符串 / 聚合体值整体作用于「下一个」子对象（当前子对象若已被
 * 扁平续填了一部分，先就地收尾、余下叶子保持为 0）；标量项在聚合体子对象上续填下一个
 * 标量叶子，填满才前进到下一个子对象。 */
typedef struct { Type*adt; int off; Node*item; } InitStep;   /* adt（C2-e1）：叶子语义类型——init_encode/gen_init_at 的 kind/尺寸判定走它。
 * M3-3b B2：类型串列退役——展开、静态编码、生成都只按 Type* 走 */
/* RFC-M4-04：符号表函数条目（W2.4-①c）。C AST 定义 / .trvo 导入条目经 ast 携带既有
 * N_FUNC；--hir 模块条目经 hr 直接挂 HirlRec，不再伪造 N_FUNC/N_BLOCK 假 AST。
 * 边界允许表（C 前端 AST 准入/降低 30 函数/42 次 + 6 原型）保留 Node* 输入，理由见
 * docs/rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md 与每函数头注释；只减不增棘轮锁。
 * 「不改 ABI」是承诺：本表只在 cc/cc.c 内部，cc/hir.h / HIR 1 文本 / ABI 不变。 */
enum { SYMFN_AST=0, SYMFN_IMPORT=1, SYMFN_HIR=2 };
typedef struct SymFn {
    int kind;
    char *name;
    Node *ast;
    int hr_ix;   /* kind=SYMFN_HIR：HIR_RECS 下标（不能存指针：GROW 会搬移数组） */
} SymFn;
/* ---- 模块状态 SYM（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 SYM.<成员>（不写 CX.xxx->）。 */
typedef struct SymState {
    Arena EXT_POOL;
    /* M3-04-3a-2：Node 负载的按函数归属（见 NodeFuncExt.ext_arena）。
     * CUR_EXT 只在 parse_block（函数体）期间非空，指向该函数专属 Arena；文件作用域、
     * 导入与生成期恒为空 → 负载落 EXT_POOL。GINIT_POOL 持久保存 hoisted static 初值
     * AST 的副本负载：hoist 时从函数 arena 重挂过来，函数 arena 销毁后 Global.init
     * 仍可安全引用。两者都是全零合法状态，无需 cx_init 赋值（零初始化即可）。 */
    Arena *CUR_EXT;
    Arena GINIT_POOL;
    /* M3-04-2d：VMT 原为定长 64，超限静默丢弃（多 VLA 形参 TU 会漏建步长表）。
       改为按需扩容；条目在函数下降后由 vmt_drop_fn 清尾。 */
    VmtEntry *VMT;
    int NVMT;
    int CAPVMT;
    /* parse_type 最近一次是否吃到 static。parse_decl 读它决定局部 static
     * 是否走“提升为唯一 BSS 全局”（文件级 static 由全局路径处理，忽略此标志）。 */
    int LAST_TYPE_STATIC;
    int LAST_TYPE_VOLATILE;   /* parse_type 最近一次是否吃到 volatile */
    int LAST_TYPE_ALIGN;   /* parse_type 最近一次吃到的 _Alignas 值（0=无；C11 6.7.5） */
    int LAST_TYPE_CONSTEXPR;   /* parse_type 最近一次是否吃到 constexpr（C23 7.12） */
    int DEF_IS_UNION;   /* struct_def_semi 的种类：1=union（由调用方置位后复位） */
    int LAST_TYPE_TAGGED;   /* parse_type 的说明符是带标签的 struct/union/enum（纯类型声明合法） */
    int PT_NO_ARRAY;   /* 调用 parse_type 前置 1：不吸收紧跟说明符的抽象数组维度 [N]（由调用方自己解析）*/
    /* typeof(_Alignas 对象) 拒绝用：名字是否指向带 _Alignas 的全局/局部 static。
     * ALND 登记的是声明节点+下标（见 parse_decl），这里按声明符名字另存一份。 */
    char *ALGN;
    int NALGN;   /* NALGN 条 × 64 字节的平铺缓冲（自举子集：不支持指向数组的指针声明符） */
    SymEnt *SE;    /* B7：统一作用域符号表条目（时间序；查找按 SK_* 过滤） */
    int NSE;
    int CAPSE;
    int *SCOPE;    /* 作用域栈：每层进层时的 NSE 基线（sym_close 截断用） */
    int NSCOPE;
    int CAPSCOPE;
    int TAG_SEQ;
    int PDEPTH;   /* 语句/表达式解析深度（包装式计数防平级累加） */
    int EDEPTH;
    int GDEPTH;   /* 表达式生成（eval）递归深度 */
    /* 堆上动态表（自举约束：静态数据区上限 262144 tryte，4096 项 × 54 tryte 的静态数组会把
     * 编译器自己的数据区顶过线——"数据区顶 335237 越过栈基址"，2026-12-05 自举实测） */
    Desg *DESG;
    int NDESG;
    int CAPDESG;
    Type *INIT_TY_ADT;     /* 正在解析的初始化列表的目标语义类型（M3-3b B2-b：类型串上下文退役） */
    int DECL_KEEP_SEMI;
    VolParam *VOLP;        /* volatile 形参表：堆上按需翻容（DEF-PARAM-01 同批；原 VOLP[128] 超限静默丢条） */
    int NVOLP;
    int CAPVOLP;
    int VOLP_PEAK;         /* 占用高水位——只给 TRV_TABLE_DEBUG 看（parse-end 时已按函数清尾，NVOLP 恒为 0） */
    int TOP_VOLATILE;
    int MEMB_VOLATILE;
    int PARAM_VOL;
    AlignDecl *ALND;       /* 局部声明的 _Alignas 侧表：堆上按需翻容（DEF-ALND-01；原 ALND[256] 第 257 个起静默丢对齐） */
    int NALND;
    int CAPALND;
    int ALND_PEAK;         /* 占用高水位——只给 TRV_TABLE_DEBUG 看（ALND 每个函数 hoist 后清尾，NALND 恒为 0） */
    /* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3 */
    /* ===================== 临时浮点拦截·语义层（2026-12-06 用户拍板）=====================
     * 触发条件是「出现浮点值计算或跨类型数值转换」，不是「出现浮点类型名」。放行的是同类型载体搬运：
     * float / double / long double 在本目标是同一种 9-tryte 表示（TF45 raw），声明、原型、指针、sizeof、
     * va_arg、同类型赋值/传参/返回都是原样拷贝，不存在语义失真；一刀切会让 #include <stdlib.h> /
     * <math.h> 的程序死在头文件里，并切断 guest libc 与 tri-tcc 编出的浮点单元之间的 .trvo ABI 衔接。
     * 一律响亮拒绝——编得过就是静默的整数语义错编：
     *   算术 + - * / % 等、复合赋值、++/--、一元负号；
     *   关系/相等比较，以及真值判断（if/while/for/do/三目的条件、!、&&、||、switch、数组下标——
     *   浮点真值即与 0.0 比较）；
     *   整数↔浮点转换：显式强转，与隐式转换（初始化、赋值、传参、返回、三目两臂不合）。
     * 时机：每条语句解析完的那一刻（parse_block 循环逐条调用）——此时块内局部变量还在解析期
     * 可见性表里；嵌套块各自负责自己那条，switch 体与外层同作用域、由 switch 语句自己走一遍。
     * 省时开关 FLOAT_SEEN：本文件没出现过浮点类型名（parse_type 置位）就整体不走查——编译器自身
     * 与绝大多数程序分文不付。
     * 豁免：P5 `_Complex` 的分量——__real__ / __imag__ 生成 struct __trv_complex 的 re/im 成员访问，
     * 既有 P5 套件对分量做整数语义运算；分量记为 -1：不参与运算检查，与任何类型相容。
     * 已知边界：函数指针的签名不进类型系统（一律 int*）——经函数指针的调用，浮点实参一律拒绝；
     * 无原型 `()`、隐式声明与变参尾部的形参类型未知，实参照常放行（va_arg 提取靠它）；
     * 聚合初始化的花括号省略写法只走查表达式、不做整浮对照。 */
    const char *CUR_FN_RET;   /* 正在解析其函数体的返回类型（return 的转换检查） */
    Type *CUR_FN_RET_ADT;     /* 同上：语义返回类型（桥接清零批） */
    const char *CUR_FN_NAME;  /* 正在解析其函数体的函数名（__func__，M2-3a B5）；函数体之外为 NULL */
    /* ===================== 类型系统 =====================
     * 类型用字符串表示：int / char / unsigned / void / va_list /
     * "struct S" / 后缀 * / 后缀 [n]（可多维）。与 cc.py 约定一致：
     *   int 与指针 = 9 tryte（WORD_TRYTES），char = 1 tryte，结构体成员按 9 对齐。
     */
    StructDef *STRUCTS;
    int NSTRUCT;
    int CAPSTRUCT;
    /* P1.4b：Type ADT 生产桥接。TYPE_STRUCT_CACHE 与 STRUCTS 同下标；
     * 先放 incomplete 占位，再 complete，支持自引用 struct 指针。 */
    Type **TYPE_STRUCT_CACHE;
    int TYPE_STRUCT_CAP;
    SymFn *FNS;
    int NFN;
    int CAPFN;
    char **PROTOS;
    int NPROT;
    int CAPPROT;   /* 原型名登记（2026-11-22）：N_CALL 符号直发的判据 */
    int *PROTNP;   /* 原型形参数（-1 = `()` 无原型信息，2026-12-04） */
    char **PROTRETS;
    Type **PROTRET_ADT;  /* M2-3a B2：与 PROTRETS 平行；原型返回函数指针且签名已知时非空 */
    int *PROTVAR;
    int CAPPRET;
    int *PROTSTATIC;   /* 原型带 static = 内部链接；后继不带存储类说明符的定义继承它（C11 6.2.2p4） */
    char ***PROTPT;   /* 原型形参类型表（逐原型指向其形参类型数组；TRV-TEMP-FLOAT-GUARD 传参转换检查） */
    Type ***PROTPT_ADT;   /* 同上：形参的语义类型（桥接清零批） */
    Global *GLOBS;
    int NGLOB;
    int CAPGLOB;
    /* M3-04-β：hoisted 局部 static 暂存（tvo_import 之后按 FNS 顺序合并进 GLOBS） */
    Global *HGLOB;
    int NHGLOB;
    int CAPHGLOB;
    /* M3-04-γ：deferred 函数（FNS 下标）——parse 期预扫不可解析名；δ 后降 */
    int *DEFER_FNS;
    int NDEFER;
    int CAPDEFER;
    char **WEAKG_NAMES;
    int NWEAKG;
    int CAPWEAKG;   /* 弱全局名集合（无目标形态）*/
    const char *current_glob_name;   /* 正在编码初值的全局名（报错用） */
    int SVAL_STRSYM;
    int SVAL_STRADDR;   /* s_static 最近折叠的字符串（-1 = 无） */
    TReloc *RELOC;
    int NRELOC;
    int CAPRELOC;
    const char *RELOC_CUR;   /* 正在编码初值的全局名 */
    unsigned char *RELOC_BASE;   /* 该全局的数据基址（算 off） */
    InitStep *ISTEPS;
    int NISTEP;
    int CAPISTEP;
    int IEXPAND_DEPTH;
    int ICONSUME_DEPTH;
    /* ===================== 局部 static 提升（0.1.20） =====================
     * C 语义：函数内 static 对象是**唯一**的、零初始化/常量初始化在 main 前完成。
     * trirv_cc 没有“函数静态区”，因此把每个声明提升为一个唯一命名的 BSS 全局：
     *   __static_<函数名>_<序号>
     * 声明点不再执行初始化（初值已进全局数据），名字解析仍由块作用域 LocVar
     * 负责（可见性=块；对象=全局）。这样递归/循环/多次调用共享同一对象，
     * 且自编译时不会退化成“每次调用重新初始化的自动变量”。 */
    int STATIC_SEQ;
} SymState;
static SymState SYM;          /* 零初始化；非零默认值见 cx_init() */
/* RFC-M4-04 符号表函数条目访问器（定义在 HirlRec 之后；早用点靠这些原型）。 */
static char *symfn_name(int i);
static Node *symfn_ast(int i);
static HirlRec *symfn_hr(int i);
static int symfn_nparams(int i);
static int symfn_variadic(int i);
static int symfn_is_static(int i);
static Type *symfn_ret_adt(int i);
static char *symfn_rettype(int i);
static Type **symfn_ptypes_adt(int i);
static char **symfn_ptypes(int i);
static char **symfn_params(int i);
static int symfn_has_fbody(int i);
static int symfn_add_ast(Node *f, int kind);
static int symfn_add_hir(HirlRec *hr, int hr_ix);

static void *ext_alloc(size_t n){
    /* M3-04-3a-2：函数体解析期间负载归本函数 Arena（随后可整体回收），
       其余（文件作用域 / 导入 / 生成期）归全文件持久池。CUR_EXT 只在
       parse_block 的调用栈上非空，所以 nnew 的调用点无需知道归属。 */
    Arena *pool=SYM.CUR_EXT?SYM.CUR_EXT:&SYM.EXT_POOL;
    void *p=arena_alloc_zero(pool,n);
    if(!p){ fprintf(stderr,"trirv_cc: out of memory（Node 负载）\n"); exit(125); }
    return p;
}
static Node* nnew(NodeKind k){
    Node*n=calloc(1,sizeof(Node)); n->k=k;
    /* 这些种类一定会用到各自的负载，创建时即挂载 */
    switch(k){
    case N_DECL: n->dx=ext_alloc(sizeof(NodeDeclExt)); break;
    case N_FUNC: n->fx=ext_alloc(sizeof(NodeFuncExt)); break;
    case N_BLOCK: case N_INITLIST: case N_SWITCH: n->lx=ext_alloc(sizeof(NodeListExt)); break;
    case N_CALL: n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->sret_off=-1; break;
    case N_SIZEOF: n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->sret_off=-1; break;   /* C2-c：fty 存 sizeof 操作数的语义类型 */
    default: break;
    }
    return n;
}
static void vmt_add_multi(Node*fn,int idx,int ndims,int elem,
                          Node **dims,long long *stats){
    if(ndims<=0 || ndims>VMT_MAXD) return;
    if(SYM.NVMT>=SYM.CAPVMT){
        int nc=SYM.CAPVMT?SYM.CAPVMT*2:16;
        VmtEntry *na=(VmtEntry*)realloc(SYM.VMT,(size_t)nc*sizeof(VmtEntry));
        if(!na){ fprintf(stderr,"trirv_cc: out of memory（VMT）\n"); exit(125); }
        SYM.VMT=na; SYM.CAPVMT=nc;
    }
    VmtEntry *e=&SYM.VMT[SYM.NVMT++];
    e->fn=fn; e->idx=idx; e->ndims=ndims; e->elem=elem;
    for(int i=0;i<ndims;i++){ e->dim[i]=dims[i]; e->stat[i]=stats[i]; }
}
/* M3-04-2a：函数下降完即删本函数的 VMT/VOLP 条目。
 * 键是 N_FUNC（常驻），条目本身只有 gen_func 消费；流式下降后不再需要。
 * 不删的后果：条目跨函数累积，且 VMT 定长 64 会在多 VLA 形参 TU 里静默丢弃。 */
static void vmt_drop_fn(Node*fn){
    int w=0;
    for(int i=0;i<SYM.NVMT;i++) if(SYM.VMT[i].fn!=fn) SYM.VMT[w++]=SYM.VMT[i];
    SYM.NVMT=w;
}
static void *grow(void*p,int*cap,int need,int sz){
    if(need>=*cap){ *cap=(*cap?*cap*2:8); while(need>=*cap)*cap*=2; p=realloc(p,*cap*sz); }
    return p;
}

/* ===================== 递归下降 Parser ===================== */
static Token* cur(void){ return tok_at(LEX.IPOS); }
static int at(const char*v){ Token*t=cur(); return t->s&&!strcmp(t->s,v)&&(t->kind==TK_OP||t->kind==TK_KW); }
static int atk(TokKind k){ return cur()->kind==k; }
/* S4：结尾记号不越过——出错恢复后各循环在文件尾停得住 */
static Token* take(void){
    Token*t=tok_at(LEX.IPOS);
    if(t->kind==TK_EOF) return t;
    LEX.IPOS++;
    return t;
}
/* 诊断用的 token 描述（2026-12-05）：TK_NUM/TK_STR 的 s 不是词文本（数字的 s 现为
   后缀串），此前 expect 报错一律打 "got '(null)'"——`_BitInt(65) x` 的真实位置
   （数字 65 处）被掩盖。只影响报错文本。 */
static void tri_wide_dec(tri_wide v,char*out,size_t cap);
static const char*tok_desc(void){
    static char nb[48];
    Token*t=cur();
    if(!t) return "?";
    if(t->kind==TK_NUM){ tri_wide_dec(t->numw,nb,sizeof(nb)); return nb; }
    if(t->kind==TK_STR) return "string literal";
    if(t->kind==TK_EOF) return "end of file";
    return t->s?t->s:"?";
}
/* 报错时的 token 上下文（TRV_CTX=1 开启，默认关——不改变任何现有输出）：
 * "expect … got …" 只给一个 token，定位嵌套声明/表达式里的出错点全靠猜。 */
static void tok_context(void){
    int i;
    for(i=LEX.IPOS-12;i<LEX.IPOS;i++)
        if(i>=0&&tok_at(i)->s) fprintf(stderr,"    tok[%d]=L%d '%s'\n",i,tok_at(i)->line,tok_at(i)->s);
    fprintf(stderr,"    tok[%d]=L%d '%s'  <- here\n",LEX.IPOS,cur()->line,tok_desc());
}
static Token* expect(const char*v){ if(!at(v)){ cx_errorf("L%d: expect '%s' got '%s'\n",cur()->line,v,tok_desc()); if(getenv("TRV_CTX")) tok_context(); return cur();} return take(); }
static int accept(const char*v){
    if(!at(v)) return 0;
    LEX.IPOS++;
    return 1;
}
/* 段表/保存栈自检（TRV_TOK_SELFTEST=1 时在 lex 之后、解析之前执行；正常产物零影响）：
 * 段边界 4095/4096、8191/8192 的 tok_at 寻址，保存栈往返，越界哨兵。 */
typedef struct { TokKind kind; tri_wide numw; char *s; int slen; int line; } TokSnap;
static void tok_snap(int i, TokSnap *o){
    Token *t=tok_at(i);
    o->kind=t->kind; o->numw=t->numw; o->s=t->s; o->slen=t->slen; o->line=t->line;
}
static int tok_snap_eq(int i, const TokSnap *o){
    Token *t=tok_at(i);
    return t->kind==o->kind&&t->numw==o->numw&&t->s==o->s&&t->slen==o->slen&&t->line==o->line;
}
static void tok_selftest(void){
    int i, bad=0, ntok=LEX.NTOK, saved=LEX.IPOS;
    TokSnap a,b,c,d,back;
    if(ntok<8193){ fprintf(stderr,"TRV_TOK_SELFTEST: ntok=%d too small (>=8193 required)\n",ntok); exit(1); }
    if(LEX.NSEG!=(ntok+TOK_SEG_SIZE-1)/TOK_SEG_SIZE) bad++;
    for(i=0;i<LEX.NSEG;i++){
        if(!LEX.SEG[i].tok||LEX.SEG[i].base!=i*TOK_SEG_SIZE) bad++;
        if(LEX.SEG[i].cap<=0||LEX.SEG[i].cap>TOK_SEG_SIZE) bad++;
    }
    for(i=0;i<ntok;i++){
        int s=i/TOK_SEG_SIZE, off=i%TOK_SEG_SIZE;
        if(tok_at(i)!=&LEX.SEG[s].tok[off]) bad++;
    }
    tok_snap(4084,&back); tok_snap(4095,&a); tok_snap(4096,&b); tok_snap(8191,&c); tok_snap(8192,&d);
    TOK_SAVE_AT(4095); TOK_RESTORE();
    if(LEX.IPOS!=4095) bad++;
    TOK_SAVE();
    take(); take(); take();
    TOK_RESTORE();
    if(LEX.IPOS!=4095) bad++;
    TOK_SAVE_AT(4096); TOK_RESTORE();
    if(LEX.IPOS!=4096) bad++;
    if(tok_at(LEX.IPOS-12)!=&LEX.SEG[0].tok[4084]) bad++;
    if(!tok_snap_eq(LEX.IPOS-12,&back)) bad++;
    if(!tok_snap_eq(4095,&a)||!tok_snap_eq(4096,&b)||!tok_snap_eq(8191,&c)||!tok_snap_eq(8192,&d)) bad++;
    if(tok_at(ntok)->kind!=TK_EOF||tok_at(ntok)->s!=NULL) bad++;
    if(tok_at(-1)->kind!=TK_EOF||tok_at(-1)->s!=NULL) bad++;
    TOK_SAVE_AT(saved); TOK_RESTORE();
    if(TOK_SP!=0) bad++;
    if(bad){ fprintf(stderr,"TRV_TOK_SELFTEST FAIL bad=%d\n",bad); exit(1); }
    printf("TRV_TOK_SELFTEST ok nseg=%d seg_size=%d\n",LEX.NSEG,TOK_SEG_SIZE);
    exit(0);
}
/* S4：名字位（声明符 / 标签 / 成员 / 形参 / goto 标签）上是数字或字符串字面量时，不能直接取 take()->s：
 * 数字记号的 s 是后缀串（多半为空），后面的 strcmp / strdup 空指针崩溃——顶层 `int 5;`、`typedef int 5;`、
 * `goto 5;` 即 SIGSEGV；`struct S { int 5; };`、`void f(int 5){}` 则静默编过。只拦这两种（其余记号照旧走
 * 原有的 expect 诊断，首条诊断不变）：报错、不吃记号、名字记空串。 */
static char* take_name(int line){
    if(atk(TK_NUM)||atk(TK_STR)){ cx_errorf("L%d: error: expected identifier, got '%s'\n",line,tok_desc()); return ""; }
    return take()->s;
}
/* 数组维度：子集只接受正整数字面量（45-trit 全精度）。
 * 上限 3^14=4782969 trytes：16MiB 栈的约 29%，给多对象留余量；
 * 禁止 atoi/int 截断造成静默小帧。 */
#define TRI_MAX_OBJ_BYTES 4782969
static void tri_wide_dec(tri_wide v,char*out,size_t cap){
    char tmp[64]; int n=0, neg=v<0;
    tri_uw u = neg ? (tri_uw)(-(v+1)) + 1 : (tri_uw)v;
    do { tmp[n++]=(char)('0'+(int)(u%10)); u/=10; } while(u);
    if(neg) tmp[n++]='-';
    if((size_t)n>=cap) n=(int)cap-1;
    for(int i=0;i<n;i++) out[i]=tmp[n-1-i];
    out[n]=0;
}
/* DEF-DECL-MIX-01（2026-12-11）的降级计数：同一声明里混写函数声明符时，块作用域的原型
 * 不登记（与既有单条块内原型同口径）——记数而不是报错。TRV_VERIFY_REPORT 里可见。 */
static int declmix_partial;
/* DEF-GLOB-CL-01（2026-12-11）：文件作用域复合字面量落地计数。按值形态剥进静态展开路，
 * 取址形态建匿名静态对象；两者都在这里计数，TRV_VERIFY_REPORT 的 gcl 字段可见。 */
static int gcl_lowered, gcl_anon_seq;
static Node *parse_expr(void);
static Node* parse_comma_expr(void);
static Node* parse_assign(void);
static int const_eval(Node*n, tri_wide*out);
static Type* incomplete_agg(Type *adt);   /* 不完整聚合体诊断（语义版，定义在后段） */
static void array_dim_text(char*out,size_t cap){
    Token*t=cur();
    /* 字面量打头的算式（int a[1+2]、a[1 ? 2 : 3]）也走常量表达式通道（M2-3a B3）：此前只认孤零零的字面量，
       其后跟运算符就报 expect ']' */
    if(t->kind!=TK_NUM||!tok_at(LEX.IPOS+1)->s||strcmp(tok_at(LEX.IPOS+1)->s,"]")){
        /* 命名常量 / 常量表达式维度（2026-12-05）：`enum {N=5}; int a[N];`、
           `constexpr int K=3; int b[K+1];`、`int c[sizeof(int)]`——C89 起就合法，
           此前只认数字字面量（"must be a positive integer literal"）。
           运行期维度（VLA）不走这里：调用方先判 TK_NUM / 标识符再分流。 */
        int dln=t->line;
        Node*de=parse_expr(); tri_wide dv=0;
        if(!const_eval(de,&dv)){
            cx_errorf("L%d: array size must be a constant expression\n",dln); strcpy(out,"1"); return;
        }
        if(dv<=0||dv>TRI_MAX_OBJ_BYTES){
            char vs[64]; tri_wide_dec(dv,vs,sizeof(vs));
            cx_errorf("L%d: array size %s outside [1, %d]\n",dln,vs,TRI_MAX_OBJ_BYTES); strcpy(out,"1"); return;
        }
        tri_wide_dec(dv,out,cap);
        return;
    }
    take();
    tri_wide v=t->numw;
    if(v<=0 || v>TRI_MAX_OBJ_BYTES){
        char vs[64]; tri_wide_dec(v,vs,sizeof(vs));
        cx_errorf("L%d: array size %s outside [1, %d]\n",
                t->line,vs,TRI_MAX_OBJ_BYTES); strcpy(out,"1"); return;
    }
    tri_wide_dec(v,out,cap);
}


static Node *parse_expr(void);
static Node *parse_stmt(void);
static Node *parse_stmt_rc(void);
static Node *parse_block(void);

/* 别名查找（B7-d）：两段式全在统一表——先块级（depth≥0，反向扫描=最内层先命中，
 * 与旧 LTDEFS 平表同序），未命中再文件级（depth<0，**正序**扫描=先来者先命中，
 * 与旧 TYPEDEFS 平表同序）。 */
static SymEnt *typedef_ent(const char*name){
    int i;
    for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==SK_TYPEDEF&&SYM.SE[i].depth>=0&&!strcmp(SYM.SE[i].name,name)) return &SYM.SE[i];
    for(i=0;i<SYM.NSE;i++) if(SYM.SE[i].kind==SK_TYPEDEF&&SYM.SE[i].depth<0&&!strcmp(SYM.SE[i].name,name)) return &SYM.SE[i];
    return NULL;
}
/* 是不是别名名（M3-3b B3-c：全部调用点都只做存在性判断，别名条目不再存类型串）。 */
static int typedef_find(const char*name){
    return typedef_ent(name)!=NULL;
}
/* 别名登记的函数类型（M2-3a B1）；查找顺序同 typedef_find（块作用域先于文件作用域）。 */
static Type *typedef_find_adt(const char*name){
    SymEnt*e=typedef_ent(name); return e?e->adt:NULL;
}
/* 别名登记的布局类型（M2-3b C1）；查找顺序同上。 */
static Type *typedef_find_ladt(const char*name){
    SymEnt*e=typedef_ent(name); return e?e->ladt:NULL;
}
static void struct_def_semi(const char*name);
static void skip_attr(void){
    /* C23 标准属性 [[…]]（2026-12-05）：语法上接受并跳过——这些属性只影响诊断/优化提示
       （maybe_unused / nodiscard / deprecated / fallthrough / noreturn / likely / unlikely /
       unsequenced / reproducible），本编译器不做相应优化与告警，忽略不改变语义。
       影响布局的属性诚实拒绝：packed（TriRV 成员是 9-tryte 槽，做不了紧排）、
       aligned（请用 _Alignas——它有完整的 lcm 对齐语义）、vector_size。 */
    while(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){
        int aln=cur()->line;
        take(); take();
        int depth=2;
        while(depth>0&&!atk(TK_EOF)){
            if(at("[")) depth++;
            else if(at("]")) depth--;
            else if(cur()->s){
                const char*w=cur()->s;
                if(!strcmp(w,"packed")){
                    cx_errorf("L%d: fatal error: [[packed]] is not supported on TriRV"
                            " (struct members are 9-tryte slots)\n",aln);
                }
                if(!strcmp(w,"aligned")){
                    cx_errorf("L%d: error: [[aligned]] is not supported; use _Alignas(N)\n",aln);
                }
                if(!strcmp(w,"vector_size")){
                    cx_errorf("L%d: error: [[gnu::vector_size]] is not supported on TriRV\n",aln);
                }
            }
            take();
        }
    }
    while(at("__attribute__")){
        take();
        if(at("(")){ int d=0; do{ if(at("("))d++; else if(at(")"))d--;
                else if(cur()->s&&(!strcmp(cur()->s,"packed")
                                   ||!strcmp(cur()->s,"__packed__"))){
                    /* TriRV 结构体成员一律占 9-tryte 槽，做不了紧排；静默忽略会把
                     * 偏移错位带到运行期——诚实拒绝（2026-12-04）。 */
                    cx_errorf("L%d: fatal error: __attribute__((packed)) is not supported"
                            " on TriRV (struct members are 9-tryte slots)\n",cur()->line);
                }
                if(atk(TK_EOF)) break; take(); }while(d>0); }
    }
}
/* 限定符：const 解析后丢弃（无写保护检查）；volatile 记入 LAST_TYPE_VOLATILE，
 * 由声明处写进 Type ADT 的 quals（TQ_VOLATILE）并强制访存。 */
static int accept_qual(void){
    if(accept("const")) return 1;
    /* restrict（C99 6.7.3.1）及 GNU 拼写：只约束别名的优化许可，本编译器不做相应优化——
     * 语法上接受即可。2026-12-05 前连语法都不认（libc 常见 `int * restrict d` 被拒）。 */
    if(accept("restrict")||accept("__restrict")||accept("__restrict__")) return 1;
    if(accept("volatile")){ SYM.LAST_TYPE_VOLATILE=1; return 1; }
    return 0;
}
static Type *expr_type_adt(Node*n);                  /* P1.5：唯一的表达式类型视图 */
static void algn_add(const char*name){
    SYM.ALGN=realloc(SYM.ALGN,(size_t)(SYM.NALGN+1)*64);
    snprintf(SYM.ALGN+(size_t)SYM.NALGN*64,64,"%s",name?name:""); SYM.NALGN++;
}
static int typeof_align_ok(const char*name);        /* 定义在 global_find 之后（查 Global.align） */
static int alignas_arg(void);                        /* C11 _Alignas 实参（定义在 ty_align_of 之后） */
static void alignas_trailing(void);
static int align_effective(const char *name,int align,int natural,int line);
static int bitint_spec(int uns);              /* C23 _BitInt(N) 说明符：返回宽度（定义在 parse_type 之后） */
/* ---- B7：作用域栈与统一表 ---- */
static void sym_open(void){
    if(SYM.NSCOPE>=SYM.CAPSCOPE){
        SYM.CAPSCOPE=SYM.CAPSCOPE?SYM.CAPSCOPE*2:64;
        SYM.SCOPE=realloc(SYM.SCOPE,(size_t)SYM.CAPSCOPE*sizeof(int));
        if(!SYM.SCOPE){ fprintf(stderr,"trirv_cc: out of memory（作用域栈）\n"); exit(125); }
    }
    SYM.SCOPE[SYM.NSCOPE++]=SYM.NSE;
}
static void sym_close(void){
    if(SYM.NSCOPE>0) SYM.NSE=SYM.SCOPE[--SYM.NSCOPE];
}
static SymEnt *sym_put(const char *name,int kind){
    if(SYM.NSE>=SYM.CAPSE){
        SYM.CAPSE=SYM.CAPSE?SYM.CAPSE*2:64;
        SYM.SE=realloc(SYM.SE,(size_t)SYM.CAPSE*sizeof(SymEnt));
        if(!SYM.SE){ fprintf(stderr,"trirv_cc: out of memory（符号表）\n"); exit(125); }
    }
    {   SymEnt*e=&SYM.SE[SYM.NSE++];
        e->name=name; e->kind=kind; e->depth=SYM.NSCOPE-1;
        e->adt=NULL; e->ladt=NULL; e->uname=NULL; e->ukind=0; e->udef=0; e->val=0;
        return e; }
}
/* 时间序反向扫描：最内层/最新登记先命中（与各原平表的反向扫描同序）。 */
static SymEnt *sym_find_top(const char *name,int kind){
    int i;
    for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==kind&&!strcmp(SYM.SE[i].name,name)) return &SYM.SE[i];
    return NULL;
}
static void ptype_push(const char *name, Type *adt){
    SymEnt*e=sym_put(name,SK_VAR);
    e->adt=adt;
}
static Type *ptype_find_adt(const char *name){
    SymEnt*e=sym_find_top(name,SK_VAR); return e?e->adt:NULL;
}
/* 是不是解析期可见的形参名（两个调用点都只做存在性判断）。 */
static int ptype_is_param(const char *name){
    return sym_find_top(name,SK_VAR)!=NULL;
}
/* C23 constexpr 对象的值表（2026-12-05）：const_eval 的 N_VAR 分支查这里——
   `constexpr int K = 3; constexpr int L = K + 1; static_assert(L == 4);`
   B7-b 迁入统一表（SK_CEXPR）：条目按时间序追加、出块由 sym_close 截断到本层基线。
   文件作用域条目在其后任何 sym_open/close 循环的基线之内，不被回收——原 depth=-1
   灰技巧连同 >512 定容上限一并退役（统一表按需扩容）。 */
static void cexpr_add(const char*name, tri_wide val){
    SymEnt*e=sym_put(name,SK_CEXPR); e->val=val;
}
static int cexpr_find(const char*name, tri_wide*out){
    SymEnt*e=sym_find_top(name,SK_CEXPR);
    if(e){ *out=e->val; return 1; }
    return 0;
}
/* 具名整型常量：constexpr 对象、枚举常量（const_eval / 静态初值折叠共用） */
static int named_const(const char*name, tri_wide*out){
    if(!name) return 0;
    if(cexpr_find(name,out)) return 1;
    { SymEnt*e=sym_find_top(name,SK_ENUMC); if(e){ *out=e->val; return 1; } }
    return 0;
}
static const char* tag_kind_str(int k){ return k==1?"union":k==2?"enum":"struct"; }
static const char* tag_uname(int i){ return (i>=0&&i<SYM.NSE)?SYM.SE[i].uname:"?"; }
/* 当前作用域的同名标签（无则 -1）。下标而非指针返回：SE 扩容会搬内容（下标不变）。 */
static int tag_same_scope(const char*name){
    int i;
    for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==SK_TAG&&!strcmp(SYM.SE[i].name,name)&&SYM.SE[i].depth==SYM.NSCOPE-1) return i;
    return -1;
}
static int tag_new(const char*name,int kind){
    SymEnt*e=sym_put(name,SK_TAG);   /* name 借用记号串（存活整编译） */
    e->ukind=kind;
    if(SYM.NSCOPE-1>=0){ char ub[112]; snprintf(ub,sizeof(ub),"%s@%d",name,SYM.TAG_SEQ++); e->uname=strdup(ub); }
    else e->uname=name;
    return SYM.NSE-1;
}
static void tag_check_kind(int i,int kind,int line){
    if(SYM.SE[i].ukind!=kind){
        cx_errorf("L%d: error: use of tag '%s' with tag type that does not match previous declaration"
                " (previously declared as %s)\n",line,SYM.SE[i].name,tag_kind_str(SYM.SE[i].ukind));
    }
}
/* 定义体开始（defining=1）或独立的 `struct S;` 声明（defining=0）：当前作用域已有同名标签
 * → 同一类型（种类须一致；重复定义报错）；没有 → 在当前作用域**新建**（遮蔽外层同名的
 * 其他类型——不同作用域的标签是不同类型，C11 6.7.2.3p5）。 */
static int tag_declare(const char*name,int kind,int line,int defining){
    int t=tag_same_scope(name);
    if(t>=0){
        tag_check_kind(t,kind,line);
        if(defining&&SYM.SE[t].udef){
            cx_errorf("L%d: error: redefinition of '%s %s'\n",line,tag_kind_str(kind),name);
        }
        return t;
    }
    return tag_new(name,kind);
}
/* 类型引用（`struct S *p;`、`struct S f(…)`、成员指针、sizeof）：当前作用域有同名标签用之；
 * 否则绑定到可见的外层标签（不新建——`struct S *p` 是最常见的写法，不能把它变成新类型）；
 * 都没有才新建（引用即前向声明）。 */
static int tag_ref(const char*name,int kind,int line){
    int i,t=tag_same_scope(name);
    if(t<0){
        for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==SK_TAG&&!strcmp(SYM.SE[i].name,name)){ t=i; break; }
    }
    if(t<0) return tag_new(name,kind);
    tag_check_kind(t,kind,line);
    return t;
}
static void ltypedef_add(const char*name,Type *adt,Type *ladt){
    /* B7-c：条目按构造借用声明处名字（Token/AST 存活整编译）。M3-3b B3-c：别名条目不再存
     * 类型串（real 形参退役），只存语义类型。 */
    SymEnt*e=sym_put(name,SK_TYPEDEF);
    e->adt=adt; e->ladt=ladt;
}
/* enum 定义体 { A [= 整型常量表达式], B, … }：成员注册到 ENUMC 表。
 * 2026-12-05 起枚举值可写常量表达式（`A = 1 << 4`、`B = A + 1`、`S = sizeof(int)`）——
 * 此前只认 ±数字字面量；表满（>256）此前静默丢弃后续常量，现诚实报错。 */
static void enum_body(void){
    tri_wide next=0;
    expect("{");
    while(!at("}")&&!atk(TK_EOF)){
        int eln;
        char*em_name;
        tri_wide em_val=next;
        if(!atk(TK_ID)) break;
        eln=cur()->line;
        em_name=take()->s;
        if(accept("=")){
            Node*ee=parse_expr();           /* C11 6.7.2.2：枚举值是 constant-expression = 条件表达式（含 ?:） */
            if(!const_eval(ee,&em_val)){
                cx_errorf("L%d: enumerator value for '%s' must be an integer constant expression\n",
                        eln,em_name);
            }
        }
        { SymEnt*e=sym_put(em_name,SK_ENUMC);   /* B7-e：名字借用记号串；块作用域由当前层基线承载 */
          e->val=em_val; }
        next=em_val+1;
        if(!accept(",")) break;
    }
    expect("}");
}
                /* P1.4b：Type ADT 驻留上下文（main 里创建）。
                                          * 2026-12-05 定义前移至此：typeof 在 parse_type 内用到。 */
static char* parse_type(void);            /* 函数体内 typeof 分支递归用到 */
static void decl_array_quals(void);       /* 抽象数组维度里的 static / 限定词（定义见声明符文法一节） */

/* 类型串的唯一打印出口（M2-3b C1）：类型串从 Type* 打印，只给代码生成与 TRVO 用。 */
static char *ty_print(Type *t){ return t?type_to_string(t):NULL; }   /* TRV-TY-EXEMPT: print 诊断/产出打印唯一出口（ty_print 驻点） C4 */
static Type *struct_type_cb(const char *agg);
/* 说明符收尾：带出语义类型与布局类型，类型串由布局类型打印；没有布局类型时按语义类型打印，
 * 两个都没有只得空串（分配失败）。 */
static char *spec_out(Type **padt, Type **pldt, Type *t, Type *lt, int nst, int *pnstars){
    if(pnstars) *pnstars=nst;
    if(padt) *padt=t;
    if(pldt) *pldt=lt;
    if(!lt) lt=t;
    return lt?ty_print(lt):strdup("");
}
/* 多声明符的后续声明符从「吸收星号之前的说明符串」起步：趁还没吃星号先记一份。 */
static void spec_pbase(Type *lt, char *pbase){
    char *bs=ty_print(lt);
    snprintf(pbase,256,"%s",bs?bs:"");
    free(bs);
}
/* 说明符按名取聚合体类型（"struct X" / "union X"）。struct_type_cb 认不出（标签还没定义）就给不完整的那份，
 * 与此前按类型串取类型的口径相同。成员里还有认不出的类型时它第一次交不出（空），但类型已进缓存，再取一次
 * 拿得到不完整的那份：语义类型沿用第一次的结果，布局类型取缓存里的——类型串照样打印得出来。 */
static void agg_spec_type(const char *name, int isu, Type **ps, Type **pl){
    Type *t=struct_type_cb(name);
    *ps=t; *pl=t?t:struct_type_cb(name);
    if(!*ps&&!*pl) *ps=*pl=type_struct_incomplete(CX.types,name+(isu?6:7),isu);
}
/* 声明符 / 说明符的数组维度套在类型的最外层：T d[N] 是 N 个 T（C11 6.7.6p1）。书写顺序 d[N][M]
 * 里先写的 N 是最外层，所以维度收齐之后从最后一维往回叠（lens 按书写顺序；空维度 [] 记 -1）。
 * 基类型自身是数组时这一点才是关键：typedef int G[2][3]; G x[2] 的 x 是 2 个 G，即 int[2][2][3]；
 * 把 [2] 接到 G 的维度后面（int[2][3][2]）会让 x 成了「2 个 [3] 个 [2]」，逐级下标的跨距全错。
 * t 为空一路返回空。 */
static Type *dims_fold(Type *t, const long long *lens, int n){
    int i;
    for(i=n-1;t&&i>=0;i--) t=type_array(CX.types,t,lens[i],0);
    return t;
}
static char *dims_print(Type *lt, const long long *lens, int n){
    lt=dims_fold(lt,lens,n);
    return lt?ty_print(lt):NULL;
}
/* 声明符维度的布局基类型：只在它自身是数组类型时返回（先脱掉本声明符的 nptr 个 '*'）；
 * 其余情况的布局串照旧接尾，与按构造打印逐字节相同。 */
static Type *dcl_arr_base(Type *lt, int nptr){
    while(lt&&nptr>0){ lt=type_ptr(CX.types,lt,0); nptr--; }
    return lt&&type_kind(lt)==TY_ARRAY?lt:NULL;
}
/* 声明符的数组维度（书写顺序）：维度表按需增长——不设新的维度上限。dims_init 之后逐维 dims_push，
 * 用完 dims_free（超过内置的 16 维才占堆）。 */
typedef struct { long long *v; long long buf[16]; int n, cap; } Dims;
static void dims_init(Dims *d){ d->v=d->buf; d->n=0; d->cap=16; }
static void dims_push(Dims *d, long long len){
    if(d->n>=d->cap){
        int nc=d->cap*2;
        long long *nv=realloc(d->v==d->buf?NULL:d->v,(size_t)nc*sizeof(long long));
        if(!nv){ fprintf(stderr,"trirv_cc: out of memory（数组维度表）\n"); exit(125); }
        if(d->v==d->buf) memcpy(nv,d->buf,sizeof d->buf);
        d->v=nv; d->cap=nc;
    }
    d->v[d->n++]=len;
}
static void dims_free(Dims *d){ if(d->v!=d->buf) free(d->v); }
/* 说明符之后的抽象数组 T[N][M]（2026-12-05）：紧跟类型的 "[" 只可能是类型名的一部分（声明 `int a[4]` 的
 * "[" 在名字之后，到不了这里）——sizeof(int[4])、_Alignof(int[4])、_Generic 关联类型、typedef int Row[4];
 * 数组别名再套维度 sizeof(A[3]) 都需要它。三个出口（typeof、别名、其余说明符）统一走这里。
 * 维度收齐后从最后一维往回叠（dims_fold）：书写顺序 = 外维在前，int[2][3] 就是 2 个 int[3]；
 * 别名自身是数组时新维在它的外层（typedef int G[2]; sizeof(G[3]) 是 int[2][3]）。
 * 维度表按需增长——不设新的维度上限。 */
static void spec_abstract_arrays(Type **pt, Type **plt){
    Type *t0=*pt, *lt0=*plt, *t=t0, *lt=lt0;
    long long dlbuf[16], *dl=dlbuf; int nd=0, cap=16;
    if(!at("[")||SYM.PT_NO_ARRAY) return;
    while(at("[")){
        take();
        decl_array_quals();                /* [static N] / [const N]（抽象形参 int[static 3]） */
        char cnt[32]=""; long long alen=-1;   /* 空维度 [] = 不完整数组类型（int[]） */
        if(!at("]")){ array_dim_text(cnt,sizeof(cnt)); alen=atoi(cnt); }
        expect("]");
        if(nd>=cap){
            long long *nb=realloc(dl==dlbuf?NULL:dl,(size_t)cap*2*sizeof(long long));
            if(!nb){ fprintf(stderr,"trirv_cc: out of memory（数组维度表）\n"); exit(125); }
            if(dl==dlbuf) memcpy(nb,dlbuf,sizeof dlbuf);
            dl=nb; cap*=2;
        }
        dl[nd++]=alen;
        lt=dims_fold(lt0,dl,nd); t=dims_fold(t0,dl,nd);
    }
    if(dl!=dlbuf) free(dl);
    *pt=t; *plt=lt;
}
/* _Complex 的载体类型：re / im 两个 TF45 字的结构体 __trv_complex（main 里的 complex_struct_init 登记）。 */
static Type *complex_type(void){
    Type *t=struct_type_cb("struct __trv_complex");
    return t?t:type_struct_incomplete(CX.types,"__trv_complex",0);
}
/* 说明符解析本体（M2-3b C1：按构造给类型）。padt 带出说明符的语义类型 S，pldt 带出布局类型 L，返回的类型串
 * 由 L 打印——说明符自己不再拼串。S 与 L 只在别名说明符上不同：别名登记时函数指针记 "int*"、函数类型别名记
 * 返回类型，别名说明符取登记的那份布局类型。只有名字的类型——关键字类型 va_list、C23 auto 的推断标记、被回落支
 * 接受的未知类型名——是不透明类型（type_opaque），名字就是类型串。
 * pbase 非空时（256 字节缓冲）带出吸收星号之前的说明符串——多声明符（int *a, b;）的后续声明符
 * 从它起步；别名自带的星号留在里面（typedef char *strp; strp a, b; 的 b 也是 strp）。
 * 按调用传参而不是记在全局：说明符里可以嵌着成员解析（struct X { T a; } x;），内层 parse_type
 * 会把全局量覆盖成成员的类型。 */
static char* parse_type_adt(Type **padt, Type **pldt, int *pnstars, char *pbase){
    Type *t=NULL, *lt=NULL;            /* 语义类型 / 布局类型 */
    int nst=0;                         /* 类型名之后吸收的星号个数 */
    skip_attr();
    if(padt) *padt=NULL;
    if(pldt) *pldt=NULL;
    if(pnstars) *pnstars=0;
    SYM.LAST_TYPE_STATIC=0;
    SYM.LAST_TYPE_VOLATILE=0;
    SYM.LAST_TYPE_ALIGN=0;
    SYM.LAST_TYPE_CONSTEXPR=0;
    SYM.LAST_TYPE_TAGGED=0;
    for(;;){
        if(accept("static")){ SYM.LAST_TYPE_STATIC=1; continue; }
        /* _Thread_local：VM 单线程，线程存储 == 静态存储（文件作用域=普通全局，块内=static） */
        if(accept("_Thread_local")){ SYM.LAST_TYPE_STATIC=1; continue; }
        if(accept("inline")||accept("register")) continue;
        if(accept("_Noreturn")||accept("__noreturn__")) continue;     /* C11：调用约定提示，不生成代码 */
        if(at("_Atomic")){
            /* C11 原子类型：VM 单线程、无内存序模型——全语义是路线 B 的非目标（蓝图「C23 完整口径」）。
             * 此前落到表达式路径报 "expect ';' got …"，位置错、不说原因。 */
            cx_errorf("L%d: error: '_Atomic' is not supported by trirv_cc (single-threaded VM; no memory model)\n",
                    cur()->line); take(); continue;
        }
        if(accept("constexpr")){ SYM.LAST_TYPE_CONSTEXPR=1; continue; }   /* C23 */
        if(accept("_Alignas")){ SYM.LAST_TYPE_ALIGN=alignas_arg(); continue; }   /* 说明符首位 */
        if(accept("auto")){
            /* C23 10.37.1：`auto` 是存储类说明符**也是**类型说明符。
             *   auto int x;   —— 旧存储类用法（后面还有类型说明符）：继续读类型。
             *   auto x = 1;   —— 类型推断：返回标记串 "auto"，由声明处用初始化式推导。 */
            if(!(atk(TK_KW)||(atk(TK_ID)&&typedef_find(cur()->s)))){
                t=lt=type_opaque(CX.types,"auto");
                return spec_out(padt,pldt,t,lt,0,pnstars);
            }
            continue;
        }
        break;
    }
    if(!(atk(TK_KW)||atk(TK_ID))){ cx_errorf("L%d: parse_type: bad token '%s'\n",cur()->line,cur()->s); return strdup(""); }
    while(accept_qual()){ }               /* 限定符：const 丢弃；volatile 记入 quals */
    while(accept("extern")){ }              /* 存储类说明符：纯引用语义（2026-11-22 A3）——
                                               不分配存储，绑定到定义单元的符号 */
    /* C11 typeof / C23 typeof_unqual（2026-12-05）：由已解析表达式的类型或类型名
     * 得到声明类型。类型形态直接取说明符的类型；表达式形态取 expr_type_adt。
     * typeof_unqual = 去顶层限定（本实现 const 丢弃、仅 volatile 记入 quals——去 volatile 即去限定）。
     * 两形态以"先试类型、失败回退表达式"区分。表达式的类型是函数指针时，类型串照旧是 "?*"——
     * type_to_string 对函数类型打 "?"，这串按一个指针字用，语义类型是带签名的那份。 */
    if(at("typeof")||at("typeof_unqual")||at("__typeof")||at("__typeof__")){
        int unqual=!strcmp(cur()->s,"typeof_unqual");
        int ln=cur()->line;
        take();
        expect("(");
        TOK_SAVE();
        if(atk(TK_KW)||atk(TK_ID)){
            /* 类型形态：先吃 ")" 确认是类型，再回溯重新取 */
            int is_ty=1;
            TOK_SAVE();
            if(atk(TK_KW)||typedef_find(cur()->s)){ (void)parse_type(); if(!at(")")) is_ty=0; }
            else is_ty=0;
            TOK_RESTORE();
            if(is_ty){ char *ts=parse_type_adt(&t,&lt,NULL,NULL); free(ts); }   /* 说明符出错时 ts 是空串、类型为空 */
        }
        if(!t&&!lt){
            TOK_RESTORE();
            Node*e=parse_expr();
            /* _Alignas 的对齐不在本编译器的类型里：typeof(_Alignas 对象) 若静默取
               基础类型，_Alignof(typeof(x)) / 按它声明的对象都会丢对齐——诚实拒绝。 */
            if(e && e->k==N_VAR && !typeof_align_ok(e->s)){
                cx_errorf("L%d: error: typeof applied to an object declared _Alignas"
                        " ('%s') is not yet supported (alignment is not carried in the type)\n",
                        ln,e->s?e->s:"?");
            }
            t=expr_type_adt(e);
            if(!t){ cx_errorf("L%d: typeof: cannot determine expression type\n",ln); t=type_basic(CX.types,TY_INT); }
            if(unqual) t=type_basic(CX.types,type_kind(t));   /* 去限定：回到基本形态（保留 kind）*/
            if(!t){ cx_errorf("L%d: typeof: unsupported expression type\n",ln); t=type_basic(CX.types,TY_INT); }
            lt=t;
        }
        else TOK_DROP();               /* 类型形态成功：保存点作废（不回溯） */
        expect(")");
        SYM.LAST_TYPE_VOLATILE=0;                  /* typeof 取源类型的限定；本实现不追踪 const */
        if(pbase) spec_pbase(lt,pbase);
        while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
        while(accept_qual()){ }           /* 指针说明符后的限定符 */
        alignas_trailing();
        spec_abstract_arrays(&t,&lt);
        skip_attr();
        return spec_out(padt,pldt,t,lt,nst,pnstars);
    }
    /* typedef 别名（0.1.16 勘误：必须放在 const/extern 之后——
     * `extern PTok *P_toks;` 曾因 extern 先行而退化成裸 "PTok*"，
     * 结构体数组下标按 9 缩放 → 词法器 token 表全错）。类型串从别名登记的布局类型打印。 */
    if(atk(TK_ID)&&typedef_find(cur()->s)){
        t=typedef_find_adt(cur()->s); lt=typedef_find_ladt(cur()->s);
        take();
        if(!lt) lt=t;
        if(pbase) spec_pbase(lt,pbase);
        while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
        while(accept_qual()){ }       /* 指针说明符后的限定词 */
        alignas_trailing();
        spec_abstract_arrays(&t,&lt);  /* 数组别名再套维度：sizeof(A[3])、int f(A[3]) */
        return spec_out(padt,pldt,t,lt,nst,pnstars);
    }
    /* char 的符号性：RISC-V psABI 规定 char 默认无符号（GCC DEFAULT_SIGNED_CHAR=0），
     * 与 TriRV 的 tryte 值域 0..242 天然吻合。故 char/unsigned char 走 LBU 零扩展，
     * 只有显式 signed char 走 LB 符号扩展取 -121..121。 */
    /* 整型变体是**不同的类型**（2026-12-05，C11 _Generic / C23 typeof 的正确性前提）：
     * 此前 long/short 一律归一成 "int"、unsigned long 归一成 "unsigned"，
     * `_Generic(1L, int: 1)` 会静默命中 int 支。本 ABI 各整型同宽（9 tryte）——
     * 区别只在类型标识（与 ILP32 下 int≡long 同宽同理）。类型串就是 Type ADT 的
     * basic_name（short / unsigned short / long / unsigned long / long long / unsigned long long）。
     * 无符号性判定见 type_is_uint_t()——按种类判，勿按 "unsigned" 全等判。 */
    if(accept("unsigned")){
        while(accept_qual()){ }              /* unsigned const char 顺序 */
        if(accept("char")) t=type_basic(CX.types,TY_UCHAR);
        else if(accept("_BitInt")) t=type_bitint(CX.types,bitint_spec(1),0);
        else if(accept("short")){ accept("int"); t=type_basic(CX.types,TY_USHORT); }
        else { int nl=0; while(accept("long")) nl++; accept("int");
               t=type_basic(CX.types,nl==0?TY_UINT:nl==1?TY_ULONG:TY_ULLONG); }
    } else if(accept("signed")){
        while(accept_qual()){ }
        if(accept("char")) t=type_basic(CX.types,TY_SCHAR);
        else if(accept("_BitInt")) t=type_bitint(CX.types,bitint_spec(0),1);
        else if(accept("short")){ accept("int"); t=type_basic(CX.types,TY_SHORT); }
        else { int nl=0; while(accept("long")) nl++; accept("int");
               t=type_basic(CX.types,nl==0?TY_INT:nl==1?TY_LONG:TY_LLONG); }
    } else if(accept("short")){
        accept("int");
        t=type_basic(CX.types,TY_SHORT);
    } else if(accept("long")){
        if(at("double")){
            take();
            /* P5 豁免：long double _Complex 与 _Complex long double 是同一类型（本目标浮点同宽）。
             * 此前这个拼写落到下面的 else、把 `_Complex` 留在原地，报的是 expect ';' got …。 */
            if(accept("_Complex")) t=complex_type();
            /* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3 */
            /* TRV-TEMP-FLOAT-GUARD: 放行——long double 是与 double 同宽的载体类型（9 tryte；声明、原型、
             * 指针、同类型搬运）；算术、比较、整浮转换在语义层拦（fsem）。此前这一支是解析期硬拒。 */
            else t=type_basic(CX.types,TY_LDOUBLE);
            LEX.FLOAT_SEEN=1;
        }
        else { int nl=0; while(accept("long")) nl++; accept("int");
               t=type_basic(CX.types,nl==0?TY_LONG:TY_LLONG); }
    } else if(accept("_BitInt")){
        /* C23 _BitInt(N)：位精度整数（2026-12-05）。对象里存 n 位二补码原始位型，
           读写经 load_mem/store_mem 做回绕/符号还原（见 bitint_of）。 */
        t=type_bitint(CX.types,bitint_spec(0),1);
    } else if(accept("__tint2")){
        /* __tint2（2026-11-23 C2 方案 A）：4-tryte/20-trit 档——存取即窄化
           （SW4 mod 3^20 截断 / LW4 sx20 符号扩展），寄存器内 int 语义 */
        t=type_basic(CX.types,TY_TINT2);
    } else if(accept("__tint")){
        /* __tint（批B）：Kleene 逻辑词（9 tryte，与 int 同宽）——& | ~ ==
           != 真值判断直发，^/序比较/算术/混 int 门控拒绝 */
        t=type_basic(CX.types,TY_TINT);
    } else if(accept("__tbool")){
        /* __tbool（批B）：1-tryte Kleene 布尔（值域 0/1/2，与 __tint 同编码）——
           有符号 LB 容器（与 tri-tcc VT_DEFSIGN 口径一致，精确往返） */
        t=type_basic(CX.types,TY_TBOOL);
    } else if(accept("_Complex")){
        /* P5：_Complex [float|double] → 两个 TF45 字的结构体 ABI
         * （re/im 各 9 tryte，总 18）。float/double 在本目标同宽。 */
        accept("long"); accept("double"); accept("float");
        t=complex_type();
        LEX.FLOAT_SEEN=1;                 /* 同是浮点类型名：分量豁免（is_cx_part）是它唯一的保护，须被走查覆盖 */
    } else if(at("double")||at("float")){
        /* 放行——独立的 double / float 是 9-tryte 载体类型（变量、形参、返回类型、指针、强转、成员、
         * typedef、sizeof(类型)…都经这里）；同类型搬运是原样拷贝，算术、比较、真值与整浮转换在语义层
         * 拦（fsem）。此前这一支是解析期硬拒（同日步骤 3 初版）。 */
        /* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3 */
        const char*kw=cur()->s; take();
        if(accept("_Complex")) t=complex_type();
        else t=type_basic(CX.types,!strcmp(kw,"double")?TY_DOUBLE:TY_FLOAT);
        LEX.FLOAT_SEEN=1;
    } else if(accept("bool")||accept("_Bool")){
        /* _Bool / bool（C99/C23）：1-tryte 对象（与 tri-tcc 同 ABI：sizeof 1、数组步长 1），
           存取即归一——赋值/初始化/传参/返回/转换一律落 0/1（见 store_mem 的 _Bool 分支、
           N_RETURN、N_CAST）。类型串与 Type ADT 的 basic_name 一致。 */
        while(accept_qual()){ }
        t=type_basic(CX.types,TY_BOOL);
    } else if(accept("int")){
        while(accept_qual()){ }
        t=type_basic(CX.types,TY_INT);
    }
    else if(accept("char")) t=type_basic(CX.types,TY_CHAR);
    else if(accept("void")) t=type_basic(CX.types,TY_VOID);
    else if(accept("enum")){
        /* enum 解析：可选名 + { 成员 }；类型=int。成员注册到 ENUMC 表，后续表达式查找
         * 为编译期常量。标签进标签命名空间（与 struct/union 同名即冲突）。 */
        SYM.LAST_TYPE_TAGGED=1;
        if(atk(TK_ID)){
            int eln=cur()->line; const char*en=cur()->s; take();
            tag_declare(en,2,eln,at("{")?1:0);
        }
        if(at("{")) enum_body();
        t=type_basic(CX.types,TY_INT);      /* enum 类型 = int */
        SYM.LAST_TYPE_TAGGED=1;
    }
    else if(at("struct")||at("union")){
        /* union（2026-12-05）：此前全文无 union——连关键字都不是。类型串 "union X"，
         * 与 "struct X" 按双键（标签, 种类）区分；布局见 struct_def_semi。 */
        int isu=!strcmp(cur()->s,"union");
        int sln=cur()->line;
        SYM.LAST_TYPE_TAGGED=1;
        take();
        skip_attr();                     /* struct __attribute__((…)) T：合法位置 */
        char aname[128];
        if(at("{")){
            /* 匿名 struct 定义（typedef struct {...} NAME; 用）：
            生成内部名并解析成员体 */
            char anm[32]; snprintf(anm,sizeof(anm),"__anon%d",LEX.ANON_SEQ++);
            { int sv=SYM.LAST_TYPE_VOLATILE; SYM.DEF_IS_UNION=isu; struct_def_semi(anm); SYM.DEF_IS_UNION=0; SYM.LAST_TYPE_VOLATILE=sv; }
            snprintf(aname,sizeof(aname),"%s %s",isu?"union":"struct",anm);
            SYM.LAST_TYPE_TAGGED=1;           /* 成员解析会复位标志：定义体之后再置位 */
        } else {
            /* 带标签的 struct T / union T。独立的 `struct T;` 是声明（当前作用域没有则新建）；
             * 其余是类型引用（绑定可见的同名标签，不新建）。类型名用 uname（块作用域唯一）。
             * 定义体由 struct_def_semi 登记（它自己再调 tag_declare(defining=1)）。 */
            char*nm=take_name(cur()->line);
            int ti=-1;
            skip_attr();                 /* struct T __attribute__((…)) {…} */
            if(nm&&*nm&&!at("{")) ti=at(";")?tag_declare(nm,isu?1:0,sln,0):tag_ref(nm,isu?1:0,sln);
            if(at("{")){ int sv=SYM.LAST_TYPE_VOLATILE; SYM.DEF_IS_UNION=isu; struct_def_semi(nm); SYM.DEF_IS_UNION=0; SYM.LAST_TYPE_VOLATILE=sv; }   /* typedef struct T {…} T; */
            if(ti<0&&nm&&*nm) ti=tag_same_scope(nm);      /* 刚定义的标签：类型名用它在当前作用域的 uname */
            if(ti>=0) snprintf(aname,sizeof(aname),"%s %s",isu?"union":"struct",tag_uname(ti));
            else snprintf(aname,sizeof(aname),"%s %s",isu?"union":"struct",nm?nm:"?");
            SYM.LAST_TYPE_TAGGED=1;           /* 成员解析会复位标志：定义体之后再置位 */
        }
        agg_spec_type(aname,isu,&t,&lt);
    }
    else if(accept("va_list")) t=lt=type_opaque(CX.types,"va_list");
    else { t=lt=type_opaque(CX.types,take()->s); }     /* 只认得名字：不透明类型，名字就是类型串 */
    if(!lt) lt=t;
    if(pbase) spec_pbase(lt,pbase);
    while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
    while(accept_qual()){ }              /* int * restrict p：指针说明符后的限定符 */
    alignas_trailing();                  /* int _Alignas(16) x; 类型之后的说明符 */
    /* 抽象数组类型 T[N]（2026-12-05）：紧跟类型的 "[" 只可能是类型名的一部分
       （声明 `int a[4]` 的 "[" 在名字之后，到不了这里）——sizeof(int[4])、
       _Alignof(int[4])、_Generic 关联类型、typedef int Row[4]; 都需要它。 */
    spec_abstract_arrays(&t,&lt);
    skip_attr();
    {   char *s=spec_out(padt,pldt,t,lt,nst,pnstars);
        if(s&&(int)strlen(s)>=252){ fprintf(stderr,"L%d: type name too long\n",cur()->line); exit(1); }
        return s; }
}
static char* parse_type(void){ return parse_type_adt(NULL,NULL,NULL,NULL); }

static Node* parse_unary(void);   /* forward：cast 在 parse_primary 里递归用 */
static char *parse_type_name(Type **fnptr, Type **adtout);   /* 类型名 = 说明符 + 抽象声明符；fnptr 仅在「指向函数的指针」时带出签名类型，adtout 恒带语义类型 */

/* cast 消歧：当前在 "(" 之后。KW 类型 -> 一定 cast。
 * （变量名与 KW 不会有交集，无需二义分析） */
static int is_cast_ambiguous(void){
    (void)0;
    return 0;   /* KW 分支总走 cast；此钩子留作将来 (fn)(x) 二义扩展 */
}

static Node* parse_initval(void);       /* 复合字面量 (T){...} 引用 */
static void gen_init_at(Type*adt,int off,Node*init,int*slot);
             /* 当前初始化列表的目标类型（指定初始化器脱糖用，定义见后） */
/* 「char 的数组」只按语义类型判：对象类型本身，或「说明符 + 吸收的星号数 + 维度数」（旧声明符循环还没有
 * 语义类型时用）。识别的是 char s[] = {"abc"} 这种花括号可省的写法（M2-3a B3）。 */
static int type_is_char_array(Type *obj){
    TypeKind k;
    if(!obj||type_kind(obj)!=TY_ARRAY) return 0;
    k=type_kind(type_base(obj));
    return k==TY_CHAR||k==TY_SCHAR||k==TY_UCHAR;
}
static int spec_is_char_array(Type *spec, int nstars, int ndim){
    Type *el; TypeKind k;
    if(!spec||nstars) return 0;
    if(type_kind(spec)==TY_ARRAY){ if(ndim) return 0; el=type_base(spec); }
    else { if(ndim!=1) return 0; el=spec; }
    k=type_kind(el);
    return k==TY_CHAR||k==TY_SCHAR||k==TY_UCHAR;
}
/* 初始化式是「花括号里单个字符串字面量」而目标类型是 char 的数组：C 里这对花括号可省，按省略后的形态交给
 * 下游（整个数组由串填充，与 char s[] = "abc" 同一条路）。此前这种写法被展开成「首元素 = 串地址」：
 * 局部静默错值、静态重定位越界。 */
static Node *unwrap_char_str(Node *init, int is_char_array){
    if(!is_char_array||!init||init->k!=N_INITLIST||init->lx->nitems!=1) return init;
    return init->lx->items[0]->k==N_STR?init->lx->items[0]:init;
}
/* 复合字面量的空第一维（M2-3a B3）：(int[]){5, 6, 7} 按初始化表回填，与声明 int a[] = {…} 同一规则。
 * 内维定长（一行 m 个标量）时：花括号子项与字符串各占一行，散项凑满一行算一行。不是这种形态的原样返回。 */
static char *compound_fill_dim(char *ty, Node *init){
    char *b=strchr(ty,'[');
    long m=1, rows=0, fill=0;
    if(!b||b[1]!=']') return ty;
    for(char *p=b+2;*p=='[';p=strchr(p,']')+1) m*=atoi(p+1);   /* atoi：自举链接单元有它（strtol 没有） */
    if(init&&init->k==N_STR) rows=init->slen;                       /* (char[]){"abc"}：slen 含结尾 NUL */
    else{
        if(!init||init->k!=N_INITLIST) return ty;
        for(int i=0;i<init->lx->nitems;i++){
            Node*it=init->lx->items[i];
            if(m>1&&(it->k==N_INITLIST||it->k==N_STR)){ rows+=(fill>0); fill=0; rows++; }
            else if(++fill>=m){ rows++; fill=0; }
        }
        rows+=(fill>0);
    }
    if(rows<1) return ty;
    char buf[256]; snprintf(buf,sizeof(buf),"%.*s[%ld]%s",(int)(b-ty),ty,rows,b+2);
    return strdup(buf);
}
static Node* parse_primary(void){
    if(atk(TK_ERR)){ take(); CX.err_bad=1; return nnew(N_ERR); }   /* S4：词法层已报错的字面量——毒化并丢弃所在语句 */
    if(atk(TK_NUM)){ Token*tk=take(); Node*n=nnew(N_NUM); n->numw=tk->numw; n->s=tk->s; return n; }
    if(atk(TK_STR)){
        Token*t=take(); Node*n=nnew(N_STR); n->s=t->s; n->slen=t->slen;
        n->numw=t->line;                        /* 借 numw 放源行（同赋值 / 调用）：落位期的诊断要指向这一行（DEF-DIAG-STRLEAF-01） */
        while(atk(TK_STR)){                        /* 相邻字符串字面量拼接 */
            Token*s2=take();
            int l1=n->slen>0?n->slen-1:0;          /* 前段去掉结尾 NUL */
            int total=l1+s2->slen;                 /* s2->slen 含 NUL */
            char*buf=malloc((size_t)total+1);
            memcpy(buf,n->s,(size_t)l1);
            memcpy(buf+l1,s2->s,(size_t)s2->slen);
            buf[total]=0; n->s=buf; n->slen=total;
        }
        return n;
    }
    /* C11 _Generic(ctrl, T1: e1, T2: e2, …, default: ed)（2026-12-05）：
     * 控制表达式**不求值**（仅取类型）；按其类型在关联列表里选一支，结果即该支
     * 表达式；未匹配且无 default = 编译错误。类型比较用规范类型串（与 typeof 同源）。
     * 本目标类型模型下各整型同宽（9 tryte）但**类型身份不同**（parse_type 自
     * 2026-12-05 起保留 short/long/long long 及无符号变体的独立类型串），
     * 故 `_Generic(1L, long: 2)` 命中 long 支、`_Generic(1, long: 2)` 不命中。 */
    if(at("_Generic")){
        int ln=cur()->line;
        take(); expect("(");
        Node*ctrl=parse_expr();
        Type*ct=expr_type_adt(ctrl);
        /* C11 6.5.1.1p3：控制表达式的类型 = 经左值转换、数组→指针、函数→指针后的类型。
         * （2026-12-05 补：此前数组实参按 "int[2]" 比对，对 int* 支落空。） */
        if(ct){
            TypeKind ck=type_kind(ct);
            if(ck==TY_ARRAY) ct=type_ptr(CX.types,type_base(ct),0);
            else if(ck==TY_FUNC) ct=type_ptr(CX.types,ct,0);
            else if(ck<TY_PTR) ct=type_basic(CX.types,ck);      /* 去顶层限定 */
        }
        char*cts=ct?type_to_string(ct):NULL; /* TRV-TY-EXEMPT: generic-dispatch _Generic 控制类型渲染（分派已 type_same 语义化，此渲染仅 no-match 诊断） C4 */
        expect(",");
        Node*chosen=NULL; Node*dflt=NULL; int ndflt=0;
        for(;;){
            int is_dflt=accept("default");
            Type*aty_adt=NULL;
            if(!is_dflt){
                /* 关联类型名带限定符（const/volatile/restrict）：trirv_cc 不追踪限定符（const 在
                   parse_type 里丢弃），带限定符的一支会与无限定的一支被当成同一类型、静默选错
                   （`_Generic(p, const char *: 2, char *: 1)` 对 char *p 选了 2）。诚实拒绝。 */
                int q=LEX.IPOS, dep=0, qhit=0;
                for(;tok_at(q)->kind!=TK_EOF;q++){
                    const char*qt=tok_at(q)->s;
                    if(!qt) continue;
                    if(!strcmp(qt,"(")||!strcmp(qt,"[")) dep++;
                    else if(!strcmp(qt,")")||!strcmp(qt,"]")) dep--;
                    else if(!strcmp(qt,":")&&dep<=0) break;
                    else if(!strcmp(qt,"const")||!strcmp(qt,"volatile")||!strcmp(qt,"restrict")
                            ||!strcmp(qt,"__restrict")||!strcmp(qt,"__restrict__")) qhit=1;
                }
                if(qhit){
                    fprintf(stderr,"L%d: UNSUPPORTED: _Generic 关联类型带限定符——trirv_cc 不追踪 const/volatile"
                                    "（请改用无限定的关联类型）\n",ln); exit(2);
                }
                parse_type_name(NULL,&aty_adt);   /* B8-d：关联类型名走语义出参（与 cast/复合字面量同一条路） */
            }
            expect(":");
            /* 延迟解析：只有匹配支才解析（非匹配支仍需 token 配平跳过） */
            int start=LEX.IPOS, depth=0;
            for(;;){
                if(atk(TK_EOF)){ fprintf(stderr,"L%d: _Generic: unterminated association list\n",ln); exit(1); }
                if(at("(")||at("[")) depth++;
                else if(at(")")||at("]")){ if(depth==0) break; depth--; }
                else if(at(",")&&depth==0) break;
                take();
            }
            int match = is_dflt ? 0 : (ct&&aty_adt&&type_same(ct,aty_adt));   /* B8-d：分派语义化；cts 只剩 no-match 诊断 */
            if(is_dflt){
                ndflt++;
                if(ndflt>1){ cx_errorf("L%d: _Generic: multiple default associations\n",ln); }
                TOK_SAVE();             /* 压入关联体末尾 sv */
                TOK_SAVE_AT(start);     /* 压入关联体起点锚点 */
                TOK_RESTORE();          /* IPOS = start */
                dflt=parse_expr();
                TOK_RESTORE();          /* IPOS = sv */
            }
            else if(match&&!chosen){
                TOK_SAVE();
                TOK_SAVE_AT(start);
                TOK_RESTORE();
                chosen=parse_expr();
                TOK_RESTORE();
            }
            if(at(",")){ take(); continue; }
            break;
        }
        expect(")");
        if(!chosen){
            if(!dflt){ cx_errorf("L%d: _Generic: no matching association for type '%s'\n",ln,cts?cts:"?"); chosen=nnew(N_ERR); }
            chosen=dflt;
        }
        return chosen;
    }
    if(accept("(")){
        /* cast 探测： "(" 后是类型关键字/typedef别名 则按 cast 解析。
         * TriRV 所有标量等宽（45-trit 字），指针 cast 是类型标注；
         * (char)/(unsigned char) 整数 cast 有 mod 243 截断语义。 */
        /* 以"能开头表达式的关键字"起始的括号不是 cast：sizeof / _Alignof / _Generic
           （它们不可能是类型名）。此前 `(sizeof(x) == 9)` 被当 cast 解析——
           `(int)(sizeof …)` 一类写法因此编不过（2026-12-05）。 */
        if((atk(TK_KW) && !at("(") && !at("__real__") && !at("__imag__")
            && !at("sizeof") && !at("_Alignof") && !at("_Generic")
            && !is_cast_ambiguous()) ||
           (atk(TK_ID) && typedef_find(cur()->s))){
            /* 统一回溯探测：parse_type 后若紧跟 '{' → 复合字面量
             * (TYPE){init}；否则回溯按 cast 解析（(char)x 等）。
             * 注意 C99 语法 (type){init} 的 ')' 在 type 之后、'{' 之前，
             * 所以 parse_type 返回时 cur==")" 需先回溯再看 "{"。 */
            TOK_SAVE();
            Type *ctgt=NULL;   /* 目标语义类型：复合字面量与强转共用出参（桥接清零批） */
            char*sv = parse_type_name(NULL,&ctgt);
            /* (type){init}：type 之后是 ')' 再 '{'——先吃 ')' 再探测 */
            expect(")");
            if(at("{")){
                TOK_DROP();   /* 复合字面量：不回退，保存槽作废 */
                Type*svadt=SYM.INIT_TY_ADT; SYM.INIT_TY_ADT=ctgt;   /* 复合字面量：列表按目标语义类型脱糖
                                                                       （DEF-CL-CTX-01：此前语义上下文是外层遗留值） */
                Node*init=parse_initval();
                SYM.INIT_TY_ADT=svadt;
                Node*n=nnew(N_COMPOUND); n->s=sv;
                if(ctgt){ n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->fty=ctgt; n->cx->sret_off=-1; }   /* 借调用负载的 fty 槽存目标语义类型 */
                n->e=unwrap_char_str(init,type_is_char_array(expr_type_adt(n)));   /* (char[]){"abc"} */
                { char *pre=sv;
                sv=compound_fill_dim(sv,n->e);
                n->s=sv;
                if(ctgt&&type_kind(ctgt)==TY_ARRAY&&sv!=pre&&sv&&strchr(sv,'[')){
                    /* 空首维被回填：ADT 最外层维度同步成列表行数（sizeof 走语义类型） */
                    Type *base=type_base(ctgt);
                    char *b=strchr(sv,'['); long rows=0;
                    if(b&&b[1]!=']') rows=atol(b+1);
                    if(rows>0) ctgt=type_array(CX.types,base,(int)rows,0);
                    n->cx->fty=ctgt;
                }
                }
                return n;
            }
            TOK_RESTORE();   /* 非 {：回溯重走 cast 路径（会再次吃 ')'） */
            { Type *cadt=NULL;
              sv = parse_type_name(&cadt,&ctgt);   /* ctgt 复用外层出参 */
              expect(")");
              Node*n=nnew(N_CAST); n->s=sv;
              if(ctgt){ n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->fty=ctgt; n->cx->sret_off=-1; }   /* 借调用负载的 fty 槽（M2-3a B2 起只存函数指针，本批起恒存） */
              n->e=parse_unary();
              return n; }
        }
        Node*n=parse_comma_expr(); expect(")"); return n;   /* 括号里是完整 expression：可带逗号 */
    }
    if(atk(TK_ID)){
        char*name=take()->s;
        if(!strcmp(name,"__func__")&&SYM.CUR_FN_NAME){
            /* C11 6.4.2.2：函数体开头隐含 static const char __func__[] = "函数名";
               按字符串字面量节点交给下游（slen 含结尾 NUL；sizeof 走 N_SIZEOF 的串分支） */
            Node*n=nnew(N_STR); n->s=strdup(SYM.CUR_FN_NAME); n->slen=(int)strlen(SYM.CUR_FN_NAME)+1;
            return n;
        }
        /* 枚举常量查找：TK_ID → N_NUM（编译期值替换；B7-e 起块作用域，内层遮蔽外层） */
        { SymEnt*ee = sym_find_top(name,SK_ENUMC);
          if (ee) {
              Node*n = nnew(N_NUM);
              n->numw = ee->val;
              return n;
          } }
        /* 变参内建：va_arg 第二个实参是类型，不能按表达式解析 */
        if(!strcmp(name,"va_start")||!strcmp(name,"va_arg")||!strcmp(name,"va_end")){
            if(accept("(")){
                Node*n=nnew(!strcmp(name,"va_start")?N_VASTART:(!strcmp(name,"va_arg")?N_VAARG:N_VAEND));
                n->e=parse_expr();
                if(n->k==N_VAARG){ Type *vadt=NULL; expect(","); n->s=parse_type_adt(&vadt,NULL,NULL,NULL);
                    if(vadt){ n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->fty=vadt; n->cx->sret_off=-1; } }
                else if(n->k==N_VASTART && at(",")){ take(); parse_expr(); } /* va_start(ap,last) */
                expect(")");
                return n;
            }
        }
        if(accept("(")){
            /* 被调名所在源行借用 num（N_CALL 不用它；Node 每多一个字段，
               自编译多耗 ~1.4MB 堆——已贴着 guest 内存上限，见 ast_release） */
            Node*n=nnew(N_CALL); n->s=name; n->numw=tok_at(LEX.IPOS-1)->line;
            int cap=0;
            if(!at(")")){
                do { n->cx->args=grow(n->cx->args,&cap,n->cx->nargs,sizeof(Node*));
                     n->cx->args[n->cx->nargs++]=parse_expr(); } while(accept(","));
            }
            expect(")");
            return n;
        }
        /* 函数指针调用：(*fp)(...) 形态（当前 token 是 "*"）。
         * 名字已消费（TK_ID 后紧跟 "(" 时早退；这里 name 后是 "(" 且再后 "*"）。
         * 实际上进入本分支时 cur=="("：name 已 take，accept 那次 "(" 没发生。 */
        if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")){
            take();                               /* ( */
            take();                               /* * */
            Node*target=parse_expr();             /* fp 表达式 */
            expect(")");
            if(accept("(")){
                Node*n=nnew(N_CALL);
                n->s=strdup("(*target)");         /* 间接调用标记 */
                n->e=target;                      /* 目标表达式挂在 e 上 */
                int cap=0;
                if(!at(")")){
                    do { n->cx->args=grow(n->cx->args,&cap,n->cx->nargs,sizeof(Node*));
                         n->cx->args[n->cx->nargs++]=parse_expr(); } while(accept(","));
                }
                expect(")");
                return n;
            }
            /* (*fp) 不跟调用：退化为普通解引用 */
            Node*d=nnew(N_DEREF); d->e=target; return d;
        }
        Node*n=nnew(N_VAR); n->s=name; return n;
    }
    int fresh=!CX.err_bad;
    cx_errorf("L%d: parse_primary: bad '%s' (prev='%s')\n",cur()->line,cur()->s,
            LEX.IPOS>0&&tok_at(LEX.IPOS-1)->s?tok_at(LEX.IPOS-1)->s:"?");
    if(fresh){ int k; for(k=LEX.IPOS-3;k<LEX.IPOS+3;k++)
        if(k>=0&&k<LEX.NTOK&&tok_at(k)->s) fprintf(stderr,"   tok[%d]='%s'\n",k,tok_at(k)->s); }
    return nnew(N_ERR);
}
static int ty_has_ptr(Type *t);   /* 前置：类型图里任一层是指针（定义在指针初始化检查之前） */
static int type_is_complex_t(Type *t);   /* 前置：_Complex 载体（struct __trv_complex）判定 */
static int type_is_float_t(Type *t);     /* 前置：常量窄化的源浮点判定（conv_narrow_const） */
static Node* parse_postfix(void){
    Node*n=parse_primary();
    for(;;){
        if(accept("[")){ Node*i=parse_comma_expr(); expect("]"); Node*x=nnew(N_INDEX); x->l=n; x->r=i; n=x; }
        else if(at("(")&&(n->k==N_DEREF||n->k==N_VAR||n->k==N_MEMBER||n->k==N_INDEX||n->k==N_CALL
                          ||(n->k==N_CAST&&ty_has_ptr(n->cx?n->cx->fty:NULL)))){   /* M3-3b B4-a：语义判定 */
            /* 间接调用（批次 2.6 加裸变量形态；M2-3a B1 加下标与调用结果形态）：
             *   (*fp)(...)          —— 解引用调用
             *   (fp)(...)           —— 裸括号（括号表达式产出 N_VAR）
             *   ((cmpfun)cmp)(...)  —— 函数指针类型 cast 后调用（qsort_nr）
             *   tab[i](...) / o.tab[i](...) / get()(…)  —— 函数指针数组的元素、调用结果
             * 目标节点原样挂 n->e（含解引用那一层），s 标记 "(*target)"；被调地址怎么取见 call_target_reg。 */
            take();                               /* ( */
            Node*call=nnew(N_CALL);
            call->s=strdup("(*target)");
            call->numw=tok_at(LEX.IPOS-1)->line;   /* 调用所在行（诊断用；N_CALL 的数值槽不放数值，只放行号） */
            call->e=n;
            int cap=0;
            if(!at(")")){
                do { call->cx->args=grow(call->cx->args,&cap,call->cx->nargs,sizeof(Node*));
                     call->cx->args[call->cx->nargs++]=parse_expr(); } while(accept(","));
            }
            expect(")");
            n=call;
        }
        else if(at(".")||at("->")){
            int arrow = at("->"); take();
            char*mt=take_name(cur()->line);
            Node*x=nnew(N_MEMBER); x->l=n; x->s=mt; x->arrow=arrow; n=x;
        }
        else if(accept("++")){ Node*x=nnew(N_POSTINC); x->e=n; x->numw=1; x->slen=cur()->line; n=x; }
        else if(accept("--")){ Node*x=nnew(N_POSTINC); x->e=n; x->numw=-1; x->slen=cur()->line; n=x; }
        else break;
    }
    return n;
}
static int ty_bytes(const char*ty);                  /* sizeof 用（定义在后段） */
static Type *expr_type_adt(Node*n);                  /* P1.5：唯一的表达式类型视图 */

/* ===================== 编译期常量表达式求值（2026-12-05，C11/C23）=====================
 * 服务于 _Static_assert / constexpr / _Alignas / 枚举 / _Generic 的整型常量表达式。
 * 口径：与运行期**逐条对齐**——算术按 45-trit 有符号字回绕；位运算按**三值本征**
 * （AND=min、OR=max、XOR=(a+b) mod 3，逐 trit；移位=乘/除 3 的幂；~ = -x-1）。
 * 黄金例见 docs/ARCH-ROUTE-B-BLUEPRINT.md STD-TRV-ABI-01（1<<1=3、6^3=0、13&7=4 …）。
 * 每条规则都以 VM 运行期为准，门禁 tests/cc_const_eval.py 让宿主与 guest 两列的
 * 折叠结果都对齐运行期实测。
 * 返回 0 = 非常量（含变量/调用/浮点），调用方决定拒绝还是回退。 */
static int const_eval(Node*n, tri_wide*out);

/* 45-trit 字的模 3^45。宿主 tri_wide 是 __int128，装得下；guest 上 tri_wide 就是 45-trit 字，
 * 3^45 在字内回绕成 0——此后硬件乘加自己按 3^45 回绕，**不能再取模**（除零：自举编译器
 * 求值带 + - * 的 _Static_assert 即 exit 136，2026-12-05 L3 实证）。下面每个助手都先判 M 是否为 0：
 * 为 0 就让硬件回绕，不为 0 才在更宽的宿主整数上模拟同一种回绕。 */
static tri_wide tri_word_mod(void){
    static tri_wide m=0; static int inited=0;
    if(!inited){ inited=1; m=1; for(int i=0;i<45;i++) m*=3; }
    return m;
}
/* 折回 45-trit 有符号字：范围 ±(3^45-1)/2，越过就减/加 3^45（VM 实测：3^44+3^44 = -3^44、
   (3^45-1)/2+1 = -(3^45-1)/2、-(3^45-1)/2-1 = +(3^45-1)/2）。 */
static tri_wide tri_wrap(tri_wide v){
    tri_wide M=tri_word_mod();
    if(!M) return v;
    v%=M;
    { tri_wide half=M/2; if(v>half) v-=M; else if(v<-half) v+=M; }
    return v;
}
/* 有符号字 → 无符号规范形 0..3^45-1（VM 实测：(unsigned)(-1) = 3^45-1） */
static tri_uw tri_to_uword(tri_wide a){
    tri_wide M=tri_word_mod();
    if(!M) return (tri_uw)a;
    { tri_uw ua=(tri_uw)(a%M); if(a<0) ua=(tri_uw)(ua+(tri_uw)M); return ua; }
}
/* 无符号规范形 → 有符号字：位运算得到的字超过 (3^45-1)/2 时按有符号读为负数
   （VM 实测：2<<44 = -3^44、5*3^44 = -3^44） */
static tri_wide tri_from_uword(tri_uw q){
    tri_wide M=tri_word_mod();
    if(!M) return (tri_wide)q;
    return tri_wrap((tri_wide)q);
}
/* 45-trit 字相乘：guest 硬件回绕；宿主 |a|,|b| ≤ 3^45，乘积到 3^90 超 __int128——
   对无符号规范形做「倍加」取模（每步中间量 < 2·3^45），不用位运算 */
static tri_wide tri_mul_wrap(tri_wide a, tri_wide b){
    tri_wide M=tri_word_mod();
    if(!M) return a*b;
    { tri_uw m=(tri_uw)M, x=tri_to_uword(a), y=tri_to_uword(b), r=0;
      while(y){
          if(y%2) r=(tri_uw)((r+x)%m);
          x=(tri_uw)((x*2)%m); y/=2;
      }
      return tri_from_uword(r); }
}
/* 三值位运算：值先规范化到无符号规范形，逐 trit 运算后转回有符号字。 */
static tri_wide tri_bitop(const char*op, tri_wide a, tri_wide b){
    tri_wide M=tri_word_mod();
    tri_uw ua=tri_to_uword(a), ub=tri_to_uword(b);
    tri_uw r=0, p=1;
    if(!strcmp(op,"<<")||!strcmp(op,">>")){
        tri_wide k=(tri_wide)ub;
        if(k<0||k>45){ return 0; }
        tri_uw q=ua;
        if(op[0]=='<'){
            /* 每步取模：宿主上不取模会累计到 3^90 溢出；guest 上 M 为 0，硬件自己回绕 */
            for(tri_wide i=0;i<k;i++){ q=(tri_uw)(q*3); if(M) q=(tri_uw)(q%(tri_uw)M); }
            return tri_from_uword(q);
        }
        for(tri_wide i=0;i<k;i++) q=(tri_uw)(q/3);
        return tri_from_uword(q);
    }
    for(int i=0;i<45;i++){
        int x=(int)(ua%3), y=(int)(ub%3), z;
        ua/=3; ub/=3;
        if(op[0]=='&') z = x<y?x:y;
        else if(op[0]=='|') z = x>y?x:y;
        else z = (x+y)%3;                      /* ^ */
        r=(tri_uw)(r+(tri_uw)z*p); p=(tri_uw)(p*3);
    }
    return tri_from_uword(r);
}
/* ---- F1：窄化的唯一常量规则（const_eval / s_static / s_ival 三处只许调这里）----
 * 目标语义取自 STD-TRV-ABI-01 的 VM 实测：char / __tbool 是 1 tryte（5 trit），
 * 收窄 = floor mod 243（值域 0..242；`(char)300`→57、`(char)-130`→113）；
 * _Bool 取真值；__tint2 = mod 3^20 后折回有符号。
 * 浮点源不在这里处理：静态浮点初值有自己的编码路径（I-31），由 from_float 让路。 */
static tri_wide conv_narrow_const(Type *to,int from_float,tri_wide v){
    int k=to?type_kind(to):TY_ERROR;
    if(from_float) return v;
    if(k==TY_CHAR||k==TY_TBOOL){ tri_wide m=v%243; if(m<0) m+=243; return m; }
    if(k==TY_BOOL) return v!=0;
    if(k==TY_TINT2){
        tri_wide P=(tri_wide)3486784401LL; tri_wide m=v%P;
        if(m<0) m+=P;
        if(m>=(tri_wide)1743392201LL) m-=P;
        return m;
    }
    return v;
}
static int const_eval(Node*n, tri_wide*out){
    if(!n) return 0;
    switch(n->k){
    case N_NUM: *out=n->numw; return 1;
    case N_SIZEOF: {
        Type *sof=n->cx?n->cx->fty:NULL;   /* C2-c：类型形态的操作数语义类型（解析期随节点） */
        int sz = sof ? (int)type_size(sof)
             : (n->e&&n->e->k==N_STR) ? n->e->slen    /* sizeof("abc") / sizeof(__func__)：串的元素数 */
             : (n->e ? (int)type_size(expr_type_adt(n->e)) : 9);
        *out=sz; return 1;
    }
    case N_UN: {
        tri_wide v;
        if(!const_eval(n->e,&v)) return 0;
        if(!strcmp(n->s,"-")) *out=tri_wrap(-v);
        else if(!strcmp(n->s,"!")) *out=(v==0);
        else if(!strcmp(n->s,"~")) *out=tri_wrap(-v-1);   /* VM 实测：~x = -x-1（~0=-1、~2=-3），不是逐 trit +1 */
        else if(!strcmp(n->s,"+")) *out=v;
        else return 0;
        return 1;
    }
    case N_CAST: { int ok=const_eval(n->e,out);
                   if(ok){ Type*ct=expr_type_adt(n); Type*st=expr_type_adt(n->e);
                           *out=conv_narrow_const(ct, st&&type_is_float_t(st), *out); }
                   return ok; }
    case N_VAR: {
        /* 命名常量（2026-12-05）：C23 constexpr 对象、枚举常量。此前两者在
           _Static_assert / _Alignas / 数组维度等常量表达式里都"不是常量"。 */
        return named_const(n->s,out);
    }
    case N_IF: {                                          /* 三目（M2-3a B3）：值取选中的一臂，另一臂不求值（C23 6.6） */
        tri_wide c;
        if(!const_eval(n->cond,&c)) return 0;
        return const_eval(c?n->then:n->els,out);
    }
    case N_BIN: {
        tri_wide a,b;
        if(!const_eval(n->l,&a)||!const_eval(n->r,&b)) return 0;
        const char*op=n->s;
        if(!strcmp(op,",")){ *out=b; return 1; }          /* 逗号：值取右操作数（ISO C 的整数常量表达式不收逗号，这里按 GCC 折叠扩展收） */
        if(!strcmp(op,"+")) *out=tri_wrap(a+b);
        else if(!strcmp(op,"-")) *out=tri_wrap(a-b);
        else if(!strcmp(op,"*")) *out=tri_mul_wrap(a,b);
        else if(!strcmp(op,"/")){ if(!b) return 0; *out=tri_wrap(a/b); }
        else if(!strcmp(op,"%")){ if(!b) return 0; *out=a%b; }
        else if(!strcmp(op,"<<")||!strcmp(op,">>")||!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^"))
            *out=tri_bitop(op,a,b);
        else if(!strcmp(op,"<")) *out=a<b;
        else if(!strcmp(op,">")) *out=a>b;
        else if(!strcmp(op,"<=")) *out=a<=b;
        else if(!strcmp(op,">=")) *out=a>=b;
        else if(!strcmp(op,"==")) *out=a==b;
        else if(!strcmp(op,"!=")) *out=a!=b;
        else if(!strcmp(op,"&&")) *out=(a!=0)&&(b!=0);
        else if(!strcmp(op,"||")) *out=(a!=0)||(b!=0);
        else return 0;
        return 1;
    }
    default: return 0;
    }
}

/* C11 _Static_assert(expr, "msg") / C23 static_assert(expr)（2026-12-05）：整型常量
 * 表达式在解析期求值；为 0 即编译错误并输出位置。C23 允许省略消息字符串。
 * 表达式非常量 = 诚实拒绝（不得静默跳过断言）。 */
static void parse_static_assert(int ln){
    tri_wide v=0;
    expect("(");
    Node*e=parse_expr();
    int ice=const_eval(e,&v);
    if(!ice){
        cx_errorf("L%d: _Static_assert: expression is not an integer constant expression\n",ln);
    }
    if(at(",")){
        take();
        if(atk(TK_STR)) take();
        else if(!at(")")){
            cx_errorf("L%d: _Static_assert: expected string literal message\n",cur()->line);
        }
    }
    expect(")");
    expect(";");
    if(ice&&v==0){
        cx_errorf("L%d: error: static assertion failed\n",ln);
    }
}
static Type *struct_type_cb(const char *ty);
static Type *struct_type_of(StructDef *sd);
static int ty_align_of(Type *adt);   /* C11 _Alignof（adt = 语义类型；ty 仍用于 StructDef 的 _Alignas 覆盖）*/
static int parse_decl_simple_adt(Type *base, char **out_ty, char **out_name,
                                 int *out_empty, Type **out_adt);

/* 剥掉最外层 n 级指针（不够剥就有多少剥多少）。多声明符（int *a, b;）的后续声明符，语义类型 =
 * 说明符的语义类型剥掉类型名之后吸收的那几个星号——按个数剥，别名自带的星号（typedef int (*F)(int);
 * F a, b;）不会被误剥成函数类型。 */
static Type *type_peel_ptr(Type *t, int n){
    while(n>0&&t&&type_kind(t)==TY_PTR){ t=type_base(t); n--; }
    return t;
}

/* ===================== 递归下降声明符（M2-3a B1，ADR-48）=====================
 * 文法（C11 6.7.6）：
 *   声明符     := 指针_opt 直接声明符
 *   指针       := '*' 限定词*
 *   直接声明符 := 标识符 | '(' 声明符 ')' | 直接声明符 '[' 维度 ']' | 直接声明符 '(' 形参表 ')'
 * 只接手旧循环处理不了的形态：括号嵌套（函数指针 / 指向数组的指针）、函数后缀（函数类型 typedef）、
 * 说明符本身是函数类型（typedef int F(int); 之后的 F *p）。简单声明符仍走旧循环，产物逐字节不变。
 * 每个声明符给两份类型：布局类型串 lty——代码生成与 TRVO 照旧吃串，指向函数的指针打印成 "int*"
 * （与旧口径相同）；语义类型——CX.types 驻留的 Type*，经 type_ptr / type_array / type_func 构造，
 * 函数指针带完整签名。算子按出现顺序入表、从后往前折叠，与 cc/type.c 的 decl_parse 同一算法：
 *   int (*d)[2]        → [名字 d, 指针, 数组 2]  → int[2] → 指向它的指针
 *   int (*tab[2])(int) → [名字, 数组 2, 函数(int), 指针] → 函数 → 指针 → 数组
 * 旧路径在四处把函数指针抹成 "int*"、签名解析后丢弃——根因是声明符靠字面匹配 ( * 名 )。 */
/* ltype（M2-3b C1）：布局类型——lty 由它打印；type 是语义类型（函数指针带签名）。 */
typedef struct { char *lty; Type *type; Type *ltype; Type *fty; const char *name; int had_empty;
                 int fn_lp, fn_lp_end, end;    /* 声明的是函数时：它自己的形参表 ( … ) 与整个声明符在记号流里的位置 */
               } DclInfo;
enum { DOP_NAME, DOP_PTR, DOP_ARR, DOP_FUNC };
typedef struct { int kind; const char *name; char dim[32]; int len;
                 Type **params; int nparams; int variadic;
                 int lp, lp_end;                /* 函数后缀的 ( … ) 在记号流里的位置 */
               } DOp;
typedef struct { DOp *v; int n, cap; } DOpList;

static int decl_declarator(DOpList *L, int abstract);
static int decl_suffixes(DOpList *L);
static int decl_parse_dcl(Type *base, Type *base_ladt, int abstract, int ret_spelling, DclInfo *out);

static void dop_add(DOpList *L, DOp op){
    if(L->n>=L->cap){
        int nc=L->cap?L->cap*2:8;
        DOp *nv=realloc(L->v,(size_t)nc*sizeof(DOp));
        if(!nv){ fprintf(stderr,"trirv_cc: out of memory（声明符算子表）\n"); exit(125); }
        L->v=nv; L->cap=nc;
    }
    L->v[L->n++]=op;
}
static void dop_free(DOpList *L){
    for(int i=0;i<L->n;i++) if(L->v[i].params) free(L->v[i].params);
    free(L->v); L->v=NULL; L->n=0; L->cap=0;
}
/* 当前记号处是不是括号声明符的起点：'(' 后紧跟 '*' 或 '(' */
static int at_complex_declarator(void){
    const char *nx=tok_at(LEX.IPOS+1)->s;
    return at("(") && nx && (!strcmp(nx,"*")||!strcmp(nx,"("));
}
/* 说明符是函数类型别名、记号却是「名字 (」：那是原型 / 定义的本来的写法（F f(int);）——别名的布局串就是
 * 返回类型的串，交给旧路径按函数处理，不走文法。 */
static int fn_alias_direct(void){
    const char *nx=tok_at(LEX.IPOS+1)->s;
    return cur()->kind==TK_ID && nx && !strcmp(nx,"(");
}
/* '[' 之内的限定词与 static（C11 6.7.6.3：形参数组 [static 3] / [const 3]）：首维退化成指针之后
 * 对代码生成没有语义，语法上接受。 */
static void decl_array_quals(void){
    while(accept_qual()){ }
    accept("static");
    while(accept_qual()){ }
}
/* 数组维度：空 [] 记 len=-1（不完整数组类型，由初始化式回填）；其余走统一通道
 * （45-trit 字面量 / 常量表达式 + 上限校验，array_dim_text）。 */
static void decl_array_dim(DOp *op){
    memset(op,0,sizeof *op);
    op->kind=DOP_ARR; op->len=-1;
    if(at("]")) return;
    array_dim_text(op->dim,sizeof(op->dim));
    op->len=atoi(op->dim);
}

static int decl_param_list(DOp *f){
    /* 函数后缀的形参表（类型、数组退化、嵌套的函数指针 / 指向数组的指针形参、...）。只要语义类型。 */
    int cap=0;
    expect("(");
    if(accept(")")) return 1;                        /* ()：不带形参信息 */
    if(at("void")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,")")){ take(); take(); return 1; }
    for(;;){
        Type *padt=NULL, *pldt=NULL;
        char dims[8][32];
        int empty[8], ndim=0;
        if(accept("...")){ f->variadic=1; break; }
        SYM.PT_NO_ARRAY=1; { char *ps=parse_type_adt(&padt,&pldt,NULL,NULL); free(ps); } SYM.PT_NO_ARRAY=0;
        while(accept_qual()){ }
        if(at_complex_declarator()){
            DclInfo di;
            if(!decl_parse_dcl(padt,pldt,1,0,&di)) return 0;
            padt=di.type;
        } else if(atk(TK_ID)) take();                 /* 形参名 */
        while(at("[")){
            if(tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }
            take(); decl_array_quals();
            if(ndim>=8){ cx_errorf("L%d: error: too many array dimensions in a parameter\n",cur()->line); return 0; }
            empty[ndim]=at("]")?1:0;
            dims[ndim][0]=0;
            if(!empty[ndim]) array_dim_text(dims[ndim],sizeof(dims[ndim]));
            expect("]");
            ndim++;
        }
        /* 数组形参退化（C11 6.7.6.3p7）：首维成指针，内层维度保留——int m[][3] 是指向 int[3] 的指针 */
        {   int i;
            for(i=ndim-1;i>=1;i--) if(!empty[i]) padt=type_array(CX.types,padt,(long long)atoi(dims[i]),0);
            if(ndim>0) padt=type_ptr(CX.types,padt,0); }
        if(!padt) padt=type_basic(CX.types,TY_INT);
        if(f->nparams>=cap){
            int nc=cap?cap*2:8;
            Type **np=realloc(f->params,(size_t)nc*sizeof(Type*));
            if(!np){ fprintf(stderr,"trirv_cc: out of memory（形参类型表）\n"); exit(125); }
            f->params=np; cap=nc;
        }
        f->params[f->nparams++]=padt;
        if(!accept(",")) break;
    }
    if(!at(")")){ cx_errorf("L%d: error: expected ')' after the parameter list\n",cur()->line); return 0; }
    take();
    return 1;
}

static int decl_declarator(DOpList *L, int abstract){
    /* 声明符 := 指针_opt 直接声明符；括号里的声明符递归，其后缀在出括号之后 */
    int nptr=0;
    DOp op;
    while(at("*")){ take(); while(accept_qual()){ } nptr++; }
    /* 直接声明符以 '(' 起头：有名字的声明符里它只能是括号声明符（函数后缀只出现在直接声明符之后），
     * 所以 int (*p)[2]、int (*(*p)[2])(int)、int ((f))(void) 都进这一支；抽象声明符里 '(' 也可能是
     * 不带名字的函数后缀（int (int)），只有 '(*…' / '((…' 才算括号声明符。 */
    if(at("(")&&(!abstract||at_complex_declarator())){
        take();
        if(!decl_declarator(L,abstract)) return 0;
        if(!at(")")){ cx_errorf("L%d: error: expected ')' to close the declarator\n",cur()->line); return 0; }
        take();
        if(!decl_suffixes(L)) return 0;
    } else if(atk(TK_ID)){
        memset(&op,0,sizeof op); op.kind=DOP_NAME; op.name=cur()->s; take();
        dop_add(L,op);
        if(!decl_suffixes(L)) return 0;
    } else {
        if(!abstract){ cx_errorf("L%d: error: expected identifier, got '%s'\n",cur()->line,tok_desc()); return 0; }   /* 与 take_name 同措辞 */
        memset(&op,0,sizeof op); op.kind=DOP_NAME;
        dop_add(L,op);
        if(!decl_suffixes(L)) return 0;
    }
    memset(&op,0,sizeof op); op.kind=DOP_PTR;
    for(int i=0;i<nptr;i++) dop_add(L,op);
    return 1;
}

static int decl_suffixes(DOpList *L){
    /* 直接声明符的后缀：数组与函数，按出现顺序入表 */
    DOp op;
    for(;;){
        if(at("[")){
            if(tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }   /* [[attr]] */
            take(); decl_array_quals(); decl_array_dim(&op);
            expect("]");
            dop_add(L,op);
        } else if(at("(")){
            memset(&op,0,sizeof op); op.kind=DOP_FUNC; op.lp=LEX.IPOS;
            if(!decl_param_list(&op)) return 0;
            op.lp_end=LEX.IPOS;
            dop_add(L,op);
        } else break;
    }
    return 1;
}

static int decl_fold(DOpList *L, Type *base, Type *base_ladt, int ret_spelling, DclInfo *out){
    /* 从最后一个算子往前把类型叠到说明符上，语义类型与布局类型各叠一份，布局类型打印成布局类型串。
     * 折叠途中「当前类型是函数」的那一层没有对象布局：再被指针包住就是函数指针，到头都没被包住则声明
     * 的是函数本身。
     * 函数指针的布局串有两种既有口径：多数位置打印成 "int*"；形参表打印成「返回类型的串 + "*"」
     * （void (*fn)(void) 的形参是 "void*"）。ret_spelling 选后一种——目标文件（TRVO）的 PARAM 记录
     * 带这个串，口径变了产物就不再逐字节相同。 */
    Type *t=base, *lt=base_ladt, *rlt=NULL;   /* t：语义类型；lt：布局类型；rlt：函数后缀出现时的返回类型 */
    /* 说明符本身是函数类型别名（typedef int F(int);）时，再套数组或函数后缀都不是合法类型 */
    int fnbase=(base&&type_kind(base)==TY_FUNC)?1:0;
    int isfunc=0, ok=1, i;
    /* 语义类型允许缺位：说明符的 Type* 构造不出来（t 进来就是空）时构造函数一路返回空，
     * 布局类型照常叠。缺位不是错误——不报错、不丢声明。 */
    if(!lt) lt=base;
    for(i=L->n-1;ok&&i>=0;i--){
        DOp *op=&L->v[i];
        if(op->kind==DOP_NAME){ out->name=op->name; continue; }
        if(op->kind==DOP_PTR){
            if(isfunc){
                lt=type_ptr(CX.types,(ret_spelling&&rlt)?rlt:type_basic(CX.types,TY_INT),0);
                isfunc=0;
            }
            else lt=type_ptr(CX.types,lt,0);
            t=type_ptr(CX.types,t,0);
        } else if(op->kind==DOP_ARR){
            if(isfunc||fnbase){ cx_errorf("L%d: error: an array of functions is not a valid type\n",cur()->line); ok=0; break; }
            if(op->len<0) out->had_empty=1;
            /* 与语义类型同序外套：折叠从最里层的后缀写起，后写的后缀是外维——int (*q)[2][3] → int[2][3]* */
            lt=type_array(CX.types,lt,op->len,0);
            t=type_array(CX.types,t,op->len,0);
        } else {
            if(isfunc||fnbase){ cx_errorf("L%d: error: a function returning a function is not a valid type\n",cur()->line); ok=0; break; }
            rlt=lt; isfunc=1;
            if(t) t=type_func(CX.types,t,op->params,op->nparams,op->variadic);
            free(op->params); op->params=NULL;
            /* 折叠从最外层往里走：后写的是最里层的函数后缀——声明的是函数时，那就是它自己的形参表 */
            out->fn_lp=op->lp; out->fn_lp_end=op->lp_end;
        }
    }
    if(ok){
        if(isfunc) lt=rlt;                          /* 声明的是函数：布局类型 = 返回类型 */
        if(t&&(isfunc||type_kind(t)==TY_FUNC)) out->fty=t;
        out->type=t; out->ltype=lt;
        out->lty=ty_print(lt);
        if(!out->lty) out->lty=strdup("int");
    }
    return ok;
}

/* 解析一个声明符。base / base_ladt = 说明符的语义类型与布局类型（首声明符的 '*' 已被 parse_type 并入）。
 * 成功返回 1；失败返回 0——此时已报错、记号停在出错处，由调用方决定怎样跳过这条声明。 */
static int decl_parse_dcl(Type *base, Type *base_ladt, int abstract, int ret_spelling, DclInfo *out){
    DOpList L={0};
    int ok;
    memset(out,0,sizeof *out);
    ok=decl_declarator(&L,abstract)&&decl_fold(&L,base,base_ladt,ret_spelling,out);
    out->end=LEX.IPOS;
    dop_free(&L);
    return ok;
}

/* 类型名（sizeof / _Alignof / 强转的操作数，C11 6.7.7）：说明符 + 可选的抽象声明符。
 * 以 "(*" 开头的抽象声明符（int (*)(int)、int (*)[3]、int (*[2])(void)）交给声明符文法，得到布局串
 * （函数指针 "int*"）；其余形态 parse_type 自己已覆盖（int *、int[3]）。此前 sizeof(int (*)(int))
 * 与 (int (*)(int))p 这类写法在说明符之后遇到 '(' 即报错。 */
static char *parse_type_name(Type **fnptr, Type **adtout){
    Type *tnadt=NULL, *tnldt=NULL, *dt=NULL;
    char *s=parse_type_adt(&tnadt,&tnldt,NULL,NULL);
    DclInfo tndi;
    dt=tnadt;                                 /* 说明符自己就是函数指针别名（(F)p）时 */
    if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")){
        if(!decl_parse_dcl(tnadt,tnldt,1,0,&tndi)) return s;   /* 已报错：记号停在出错处 */
        if(!tndi.fty) s=tndi.lty;
        dt=tndi.type;
    }
    /* 类型名是「指向函数的指针」时带出它的语义类型（强转后即调用的目标要靠它建返回缓冲区） */
    if(fnptr) *fnptr=(dt&&type_kind(dt)==TY_PTR&&type_kind(type_base(dt))==TY_FUNC)?dt:NULL;
    if(adtout) *adtout=dt;                  /* 按构造的语义类型：强转 / 复合字面量 / _Alignof 直接用它 */
    return s;
}

/* —— 形参表里的两件配套（定义在 parse_program 之前）—— */
/* 括号声明符形参（当前记号是开头的 '('）里有没有函数后缀：有 = 函数指针 / 函数指针数组，整个声明符交给
 * 文法；没有 = 指向数组的指针 (*p)[m][k]，运行期维度留给原来的 VMT 循环。扫到本形参表的 ',' 或 ')' 为止。 */
static int param_fn_suffix(void){
    int i, depth=1;                      /* 开头的 '(' 已算在内 */
    for(i=LEX.IPOS+1;;i++){
        if(tok_at(i)->kind==TK_EOF) return 0;
        { const char *s=tok_at(i)->s;
        if(!s) continue;                 /* TK_NUM / TK_STR 的 s 为空 */
        if(!strcmp(s,"(")){ if(depth==0) return 1; depth++; }
        else if(!strcmp(s,"[")) depth++;
        else if(!strcmp(s,"]")){ if(depth>0) depth--; }
        else if(!strcmp(s,")")){ if(depth==0) return 0; depth--; }
        else if(!strcmp(s,",")&&depth==0) return 0;
        }
    }
    return 0;
}
/* 越界安全的记号读取：分段表按 NTOK 定界、越界返回 &TOK_NIL 哨兵，文件尾前瞻不得直取 */
static const char *tok_s(int i){ return tok_at(i)->s; }
static int tok_kind(int i){ return tok_at(i)->kind; }
/* tok[lp] 是形参表开头的 '('：扫到配对的 ')'，看后面是不是函数体的 '{' */
static int params_then_body(int lp){
    int i, d=0;
    for(i=lp;;i++){
        if(tok_at(i)->kind==TK_EOF) return 0;
        { const char *s=tok_at(i)->s;
        if(!s) continue;
        if(!strcmp(s,"(")||!strcmp(s,"[")) d++;
        else if(!strcmp(s,")")||!strcmp(s,"]")){
            d--;
            if(d==0){ const char *nx=tok_s(i+1); return nx&&!strcmp(nx,"{"); }
        }
        }
    }
    return 0;
}
/* 声明符出错后的收尾：跳到本形参的末尾（同一形参表里的 ',' 或收尾的 ')'），让外面的循环照常往下走 */
static void decl_skip_param(void){
    int d=0;
    while(!atk(TK_EOF)){
        if(at("(")||at("[")) d++;
        else if(at(")")){ if(d==0) return; d--; }
        else if(d==0&&(at(",")||at(";")||at("{"))) return;
        take();
    }
}
/* 数组形参退化成指针后的布局串（C11 6.7.6.3p7）：去掉第一维、尾加 '*'。
 * "int*[2]" → "int**"；"int*[2][3]" → "int*[3]*"（指向数组的指针）；不是数组则原样返回。 */
static char *param_decay_lty(const char *lty){
    const char *br=strchr(lty,'['), *cl=br?strchr(br,']'):NULL;
    char buf[256];
    size_t pl, rl;
    if(!br||!cl) return strdup(lty);
    pl=(size_t)(br-lty); rl=strlen(cl+1);
    if(pl+rl+2>sizeof(buf)) return strdup(lty);
    memcpy(buf,lty,pl); memcpy(buf+pl,cl+1,rl);
    buf[pl+rl]='*'; buf[pl+rl+1]=0;
    return strdup(buf);
}
/* expr_type 字符串 shim 已退场（P1.5）：类型判定统一走 expr_type_adt。 */
static Node* parse_unary(void){
    if(getenv("TRV_MEMB")&&cur()->s&&!strncmp(cur()->s,"size",4)) fprintf(stderr,"[unary] cur='%s'\n",cur()->s);
    /* C11 _Alignof(T) / C23 alignof(T)（2026-12-05）：解析期折叠为 N_NUM。
     * 只接受类型形态（标准亦只定义 _Alignof(type-name)）；表达式形态诚实拒绝。 */
    if(at("_Alignof")||at("alignof")){
        int ln=cur()->line;
        take();
        if(!at("(")){ cx_errorf("L%d: %s requires a parenthesized type name\n",ln,tok_at(LEX.IPOS-1)->s);return nnew(N_ERR); }
        take();
        { Type *aladt=NULL; (void)parse_type_name(NULL,&aladt);
        expect(")");
        { Type *ibad=incomplete_agg(aladt);           /* 按语义类型判（M3-3b B3-a） */
          if(ibad){
            char *ib=ty_print(ibad);
            cx_errorf("L%d: error: invalid application of '_Alignof' to an incomplete type '%s'\n",ln,ib?ib:"?"); free(ib); return nnew(N_ERR);
          } }
        Node*n=nnew(N_NUM);
        n->numw=ty_align_of(aladt);
        return n;
        }                                   /* aladt 声明块 */
    }                                       /* _Alignof */
    /* sizeof（批次 6.3a：musl `sizeof *f` / `sizeof(struct S)` 面）——
     * 编译期常量折叠为 N_NUM。括号形态优先按类型名解析（类型起始词或
     * typedef 名判定；误入表达式时回溯），表达式形态含无括号一元式。 */
    if(at("sizeof")){
        take();
        static const char*tykw[]={"int","char","void","unsigned","signed",
                                  "struct","union","const","va_list","__tint2","__tint","__tbool",
                                  "long","short","bool","_Bool","enum","_Complex","double","float",
                                  "typeof","typeof_unqual","__typeof","__typeof__",
                                  "_Alignas","constexpr","_Thread_local","_BitInt",NULL};   /* 2026-12-05：C11/C23 */
        Node*out=nnew(N_SIZEOF);
        if(at("(")){
            /* 前瞻判定（IPOS+1，"(" 尚未吃掉——at() 只看当前词，曾用
             * at(tykw) 测 "(" 恒假致 sizeof(类型) 全数坠入表达式路） */
            int is_type=0;
            { Token*n1=tok_at(LEX.IPOS+1);
              for(int k=0;tykw[k];k++) if(n1->s&&!strcmp(n1->s,tykw[k])){is_type=1;break;}
              if(!is_type&&n1->kind==TK_ID&&typedef_find(n1->s)) is_type=1; }
            take();                                  /* ( */
            if(is_type){
                { Type*sadt=NULL; char*ty=parse_type_name(NULL,&sadt);
                expect(")");
                { Type*ibad=incomplete_agg(sadt);      /* 按语义类型判（M3-3b B3-a） */
                  if(ibad){
                    char *ibn=ty_print(ibad);
                    cx_errorf("L%d: error: invalid application of 'sizeof' to an incomplete type '%s'\n",
                            tok_at(LEX.IPOS-1)->line,ibn?ibn:"?"); free(ibn); return nnew(N_ERR);
                  } }
                out->s=strdup(ty);
                out->cx->fty=sadt; }   /* C2-c：操作数语义类型随节点（三处消费点 type_size 直取） */                   /* gen 期折叠（局部类型
                 * 解析期未入 LOC 表——解析期折叠曾得 int 幻影 9，审计侧案发点） */
                return out;
            }
            out->e=parse_comma_expr();                 /* 非类型：表达式形态（括号是 sizeof 自己的，操作数可带逗号） */
            expect(")");
            return out;
        }
        out->e=parse_unary();                        /* sizeof *f / sizeof x */
        return out;
    }
    if(atk(TK_KW)&&(!strcmp(cur()->s,"__real__")||!strcmp(cur()->s,"__imag__"))){
        int im=!strcmp(cur()->s,"__imag__"); take();
        Node*x=nnew(N_MEMBER); x->s=im?"im":"re"; x->l=parse_unary();
        return x;
    }
    if(accept("++")){ int ln=cur()->line; Node*x=nnew(N_PREINC); x->numw=1; x->e=parse_unary(); x->slen=ln; return x; }
    if(accept("--")){ int ln=cur()->line; Node*x=nnew(N_PREINC); x->numw=-1; x->e=parse_unary(); x->slen=ln; return x; }
    if(accept("-")){ Node*x=nnew(N_UN); x->s="-"; x->e=parse_unary(); return x; }
    if(accept("+")){ return parse_unary(); }
    if(accept("!")){ Node*x=nnew(N_UN); x->s="!"; x->e=parse_unary(); return x; }
    if(accept("~")){ Node*x=nnew(N_UN); x->s="~"; x->e=parse_unary(); return x; }
    if(accept("*")){ Node*x=nnew(N_DEREF); x->e=parse_unary(); return x; }
    if(accept("&")){ Node*x=nnew(N_ADDR); x->e=parse_unary(); return x; }
    return parse_postfix();
}
/* 二元优先级 climbing */
static int prec(const char*op){
    if(!strcmp(op,"*")||!strcmp(op,"/")||!strcmp(op,"%"))return 10;
    if(!strcmp(op,"+")||!strcmp(op,"-"))return 9;
    if(!strcmp(op,"<<")||!strcmp(op,">>"))return 8;
    if(!strcmp(op,"<")||!strcmp(op,"<=")||!strcmp(op,">")||!strcmp(op,">="))return 7;
    if(!strcmp(op,"==")||!strcmp(op,"!="))return 6;
    if(!strcmp(op,"&"))return 5;
    if(!strcmp(op,"^"))return 4;
    if(!strcmp(op,"|"))return 3;
    if(!strcmp(op,"&&"))return 2;
    if(!strcmp(op,"||"))return 1;
    return -1;
}
static Node* parse_bin(int minp){
    Node*l=parse_unary();
    for(;;){
        Token*t=cur(); if(t->kind!=TK_OP)break;
        int p=prec(t->s); if(p<minp)break;
        take(); Node*r=parse_bin(p+1);
        Node*x=nnew(N_BIN); x->s=t->s; x->l=l; x->r=r; l=x;
    }
    return l;
}
static Node* parse_expr_r(void);            /* 0.1.16：三目在赋值右侧 */
static Node* parse_assign(void){
    Node*l=parse_bin(1);
    if(at("=")){
        take(); Node*r=parse_expr_r();
        Node*x=nnew(N_ASSIGN); x->l=l; x->r=r; x->numw=cur()->line; return x;   /* 数值槽放行号（左值诊断用） */
    }
    /* 复合赋值 a+=b -> a = a+b */
    static const char*cs[]={"*=","/=","%=","+=","-=","<<=",">>=","&=","^=","|=",NULL};
    for(int i=0;cs[i];i++) if(at(cs[i])){
        take(); Node*r=parse_expr_r();
        char op[4]; strncpy(op,cs[i],strlen(cs[i])-1); op[strlen(cs[i])-1]=0;
        Node*bin=nnew(N_BIN); bin->s=strdup(op); bin->l=l; bin->r=r;
        Node*x=nnew(N_ASSIGN); x->l=l; x->r=bin; x->numw=cur()->line;
        /* DEF-COMPOUND-AGG-01：C23 6.5.16.2 要求左操作数是可修改的算术类型左值
         * （指针仅 += / -=）。聚合体左值此前只在任一侧浮点时才被检查，且那套检查
         * 受 FLOAT_SEEN 门控——`struct S s; s *= 1;` 两侧都非浮点，语义走查整体跳过，
         * 于是被放行、再被代码生成整块拷贝，值静默不变。判据放在解析层展开处：
         * 总是执行，解析错误保证零产物，且类型在此已登记。 */
        { Type*clt=expr_type_adt(l);
          /* P5 `_Complex` 在载体层是 struct __trv_complex，但语义上是算术类型
           * （C23 6.2.5p11），复合赋值合法；不排除会把 `z1 += z2` 误拒。 */
          if(clt&&!type_is_complex_t(clt)
             &&(type_kind(clt)==TY_STRUCT||type_kind(clt)==TY_UNION))
              cx_errorf("L%d: error: compound assignment '%s=' to aggregate type is not allowed"
                        " (C23 6.5.16.2 requires an arithmetic type)\n",(int)x->numw,op); }
        return x;
    }
    return l;
}
static Node* parse_expr_r(void){  /* F8f 包装式：体在此，帽在包装 */
    /* 三目 cond ? a : b（右结合，优先级在赋值之上、|| 之下） */
    Node*c=parse_assign();
    if(at("?")){
        take();
        Node*a=parse_comma_expr();          /* C11 6.5.15：第二操作数是 expression，可带逗号 */
        expect(":");
        Node*b=parse_expr();
        Node*n=nnew(N_IF);
        n->cond=c; n->then=a; n->els=b;
        return n;
    }
    return c;
}

/* 0.1.21/0.1.22：AST 递归深度帽统一口径。旧 20000 只按宿主 8MB 栈校准；
 * 自举编译器在 guest 栈上运行（16 MiB）。帽取 4320——项目离散数学库的
 * 全息维度常数（Sovereign.Algebra.Holographic.4320D 的 refl 分解；
 * Sovereign.Synthesis.Physics.HolographicSpace.theorem-maximality-4320）：
 *   4320 = 2×12×36×5
 *        （手征 × Z/12Z 涡旋根 × 水态 36=3×12 × 五行）
 *        = 3^6×6 − 54
 *        （T^6=GF(3)^6 的 729 格点 × 六爻方向 6，减去规范群
 *          G = (F₃,+)³ ⋊ F₃^* 的阶 54 = 3^3×2 的规范等价自由度。
 *          3 阶因子是特征 3 域的**加法群** (F₃,+)：生成元作用 x↦x+1
 *          （平移），对应库 ProjectiveCore 的 c3 x = x ⊕ T₁ / x +₃ y
 *          = x ⊕ y；**不是乘法群**——F₃ 的乘法群 F₃^* = {±1} 只有 2 阶，
 *          它以取负 x↦−x（手征/Frobenius，库的 c2: T₁↔T₂）作用在加法
 *          三元组上。即 4320 个独立自由度/基模。轨道分解是
 *          27×1+54×13=729，“轨道数=4320”在数学库中已作为假命题撤除，
 *          勿混用。）
 * 不是 2^12=4096 这类二进制口径。工程余量：4320 层 × 实测 ~2.1KB/层
 * ≈9.1 MiB，16 MiB 栈留约 1.75×。解析/初始化器/表达式生成/语句生成
 * 四处同帽，超帽诚实报错，绝不靠栈溢出（曾静默破坏记号表/AST → 乱码
 * token/duplicate main）。 */
#define AST_DEPTH_MAX 4320
static Node* parse_stmt_r(void);
static Node* parse_initval_r(void);
static int eval_r(Node*n);
static void gen_stmt_r(Node*n);
static StructDef* struct_find(const char*ty);
static int is_array(const char*ty);
static int is_ptr(const char*ty);
static char* array_elem(const char*ty);
static int obj_size(Type *t);   /* 前置：对象尺寸（语义版，定义在尺寸解码入口之后） */
static void desg_add(Node*item,int is_member,const char*name,int index,int line){
    if(SYM.NDESG>=SYM.CAPDESG){
        SYM.CAPDESG=SYM.CAPDESG?SYM.CAPDESG*2:256;
        SYM.DESG=realloc(SYM.DESG,(size_t)SYM.CAPDESG*sizeof(Desg));
    }
    SYM.DESG[SYM.NDESG].item=item; SYM.DESG[SYM.NDESG].is_member=is_member; SYM.DESG[SYM.NDESG].name=name;
    SYM.DESG[SYM.NDESG].index=index; SYM.DESG[SYM.NDESG].line=line; SYM.DESG[SYM.NDESG].used=0;   /* used 必须显式清零：
        表改到堆上后不再是 BSS（ASan 构建实测：残留非零 → 设计器被当成已消费 → 生成期无限递归） */
    SYM.NDESG++;
}
/* 下标而非指针（表会扩容搬家）；-1 = 无 */
static int desg_of(Node*item){
    for(int i=SYM.NDESG-1;i>=0;i--) if(SYM.DESG[i].item==item&&!SYM.DESG[i].used) return i;
    return -1;
}
static Node* init_zero_node(void){
    Node*z=nnew(N_NUM); z->numw=0; return z;
}
static int is_auto_t(Type *t);    /* C3：TY_OPAQUE(auto) 语义判定（定义在合成槽区） */
static int is_va_list_t(Type *t); /* 同上（va_list） */
static StructDef* struct_of(Type *t);            /* 前置：布局表按 Type* 恒等反查（定义在后段） */
static int init_member_index(Type*adt,const char*name){
    StructDef*sd=struct_of(adt);           /* M3-3b B2：语义键 */
    if(!sd) return -1;
    for(int i=0;i<sd->nm;i++) if(!strcmp(sd->m[i].name,name)) return i;
    return -1;
}
/* ---- 叶子字段视图（ADR-52 §4.2）：初始化落位的统一坐标 ----
 * 槽 = 位置项可以从本层列表直接命中的子对象：数组的各元素；结构体的普通成员各一槽、匿名 struct/union 整组一槽；
 * union 只有首槽（C11 6.7.9：一份列表只初始化 union 的一个成员）。标量叶子 = 按位置走的叶子，agg_cap = 叶子数。
 * 光标 = (槽 k, 槽内叶子 p)。成员下标只用于按名查找，不参与排位——2026-12-05 加匿名成员之前成员下标恰等于
 * 槽下标，之后分叉（DEF-INIT-ANON-02）；多叶子槽里「一格」也不等于「一个叶子」（DEF-INIT-DESIG-01）。 */
static Type*slot_adt(StructDef*sd,int mi);   /* 前置：槽三件与叶子容量定义在初始化展开区 */
static int slot_next(StructDef*sd,int mi);
static int agg_cap(Type*adt);
static int init_item_whole(Node*it,Type*subadt);
static int init_slot_place(Type*sat,int soff,int pos,Node*it,Type**tgt,int*toff,int*whole);
static int view_nslot(Type*adt){                 /* 槽数；标量 0；不完整数组 -1 */
    StructDef*sd; Type*et; int es,c;
    if(!adt) return 0;
    if(type_kind(adt)==TY_ARRAY){
        et=type_base(adt); es=(int)type_size(et);
        c=es>0?(int)(type_size(adt)/es):0;
        return c>0?c:-1;
    }
    sd=struct_of(adt);
    if(!sd) return 0;
    if(sd->is_union) return 1;
    c=0;
    for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)) c++;
    return c;
}
static int view_slot_mi(StructDef*sd,int k){     /* 槽 k 的首成员下标（越界 = sd->nm） */
    int mi=0;
    while(k>0&&mi<sd->nm){ mi=slot_next(sd,mi); k--; }
    return mi;
}
static int view_mslot(StructDef*sd,int mi){      /* 成员 mi 所在的槽：数起点在它之前的槽，停在包含它的那一槽 */
    int k=0, i=0, nx;
    while(i<sd->nm&&i<mi){
        nx=slot_next(sd,i);
        if(mi<nx) break;
        i=nx; k++;
    }
    return k;
}
static Type*view_slot(Type*adt,int k){           /* 槽 k 的语义类型（匿名组 = 匿名聚合体自身）；越界 NULL */
    StructDef*sd; int mi;
    if(!adt||k<0) return NULL;
    if(type_kind(adt)==TY_ARRAY) return type_base(adt);
    sd=struct_of(adt);
    if(!sd) return NULL;
    mi=view_slot_mi(sd,k);
    if(mi>=sd->nm) return NULL;
    return slot_adt(sd,mi);
}
static int slot_cap(Type*adt,int k){             /* 槽的叶子数；取不到按 1 */
    Type*st=view_slot(adt,k); int c=st?agg_cap(st):1;
    return c>0?c:1;
}
/* 光标推进（与展开器 init_slot_item 共用位置决策 init_slot_place）：叶子项 p+1（槽满进下一槽）；整体项
 * （子列表 / 字符串 / 聚合体值）按它实际占掉的子对象推进——子列表占从 p 起的最大子对象，字符串占从 p 起
 * 第一个 char 数组——占满即进下一槽。DEF-INIT-STR-01（2026-12-10）：此前整体项在 p>0 时一律「关掉当前槽」，
 * 与展开器是同一个错（`struct P a[2] = { 1, "ab", 2, [1].n[2] = 9 }` 的 2 被归进 a[0]、展开时丢弃）。 */
static void cursor_step(Type*adt,int*k,int*p,Node*it){
    int np=init_slot_place(view_slot(adt,*k),0,*p,it,NULL,NULL,NULL);
    if(np>=slot_cap(adt,*k)){ (*k)++; *p=0; } else *p=np;
}
/* 把带设计器的列表展开成位置列表（原地替换 items）。ADR-52 §4.3：位置表按槽索引、光标按叶子推进；
 * skip = union 之下的空位不写。 */
static Node* parse_initval(void);
static void init_desugar_h(Type*adt,Node*n,int skip);
static void init_desugar_union(Type*adt,StructDef*sd,Node*n,int selfi);
static void init_oom(const char*what){ fprintf(stderr,"trirv_cc: out of memory（%s）\n",what); exit(125); }
/* 空位（ADR-52 §4.4）：槽里没有被显式初始化的子对象。
 * skip（union 之下）→ 不写：union 的任何字节都可能已被别的成员的显式项写过，补零会盖掉它；
 * 叶子数为 1 的槽 → 零节点（现版行为；清零契约下冗余，保留它为的是生成代码逐字节不变）；
 * 多叶子槽 → {0}：展开后是「首叶子写 0」一步并整槽跳过，等于现版落在槽首的那一步，而后面的表项
 * 不再被误当成槽内的后续叶子（DEF-INIT-DESIG-01）。 */
static Node*init_hole(Type*st,int skip){
    Node*z=init_zero_node(),*h;
    if(!st) return z;
    if(skip) return nnew(N_INITLIST);
    if(agg_cap(st)<=1) return z;
    h=nnew(N_INITLIST);
    h->lx->items=malloc(sizeof(Node*));
    if(!h->lx->items) init_oom("初始化空位");
    h->lx->nitems=1; h->lx->items[0]=z;
    return h;
}
/* 设计器命中的槽；不合法时报诊断并返回 -1。is_member：1 成员名 / 0 下标 / 2 槽（解析器为匿名层建的内部设计器） */
static int desg_slot(Type*adt,Desg*d){
    char*tn;
    if(d->is_member==1){
        int mi=init_member_index(adt,d->name);
        if(mi<0){
            tn=ty_print(adt);
            cx_errorf("L%d: error: unknown field '%s' in initializer of '%s'\n",d->line,d->name?d->name:"?",tn?tn:"?");
            free(tn); return -1;
        }
        return view_mslot(struct_of(adt),mi);
    }
    if(d->is_member==2) return d->index;
    if(!(adt&&type_kind(adt)==TY_ARRAY)){
        tn=ty_print(adt);
        cx_errorf("L%d: error: array designator used on non-array type '%s'\n",d->line,tn?tn:"?");
        free(tn); return -1;
    }
    return d->index;
}
static void init_desugar_h(Type*adt,Node*n,int skip){
    StructDef*sd=struct_of(adt);
    int selfi=desg_of(n);                     /* 本列表自身的设计器（链式包装列表） */
    int any=selfi>=0, ni=n->lx->nitems, ck=0, cp=0, maxk=-1;   /* ck/cp：本层叶子光标 */
    Node**vals,**out,***ent; int*slot,*ecap,*ene; unsigned char*ovr;
    for(int i=0;i<ni;i++) if(desg_of(n->lx->items[i])>=0) any=1;
    if(sd&&sd->is_union){                     /* union 层：只进入一个成员（ADR-52 §4.5） */
        Node*f=ni>0?n->lx->items[0]:NULL;
        if(any) init_desugar_union(adt,sd,n,selfi);
        /* 纯位置列表：超出首成员容量的项是多余项。带花括号的子列表解析完脱糖一次、父表收尾还会再来一次——
         * 脱糖后的 union 列表每一项都是成员跳转项，不能按位置列表截 */
        else if(ni>slot_cap(adt,0)&&!(f&&f->k==N_INITLIST&&f->numw>0)) n->lx->nitems=slot_cap(adt,0);
        return;
    }
    if(!any) return;                          /* 纯位置列表：原样 */
    vals=malloc(sizeof(Node*)*(size_t)(ni?ni:1));
    slot=malloc(sizeof(int)*(size_t)(ni?ni:1));
    ovr=calloc((size_t)(ni?ni:1),1);
    if(!vals||!slot||!ovr) init_oom("设计器脱糖");
    for(int i=0;i<ni;i++){                    /* 一次遍历：每个初始化项落到哪个槽 */
        Node*item=n->lx->items[i],*val;
        int di=desg_of(item); Desg*d=di<0?NULL:&SYM.DESG[di];
        int k;
        if(i==0&&selfi>=0){ d=&SYM.DESG[selfi]; val=item; }   /* 本列表自身是包装：第 0 项整体是它的内容
                                                               （哪怕第 0 项又是更深一层的包装——它的设计器属于下一层） */
        else if(d) val=d->item->lx->items[0];                  /* 项级设计器：拆掉一层包装 */
        else val=item;
        if(d){
            k=desg_slot(adt,d);
            if(k<0){ free(vals); free(slot); free(ovr); return; }
            ovr[i]=!(val->k==N_INITLIST&&desg_of(val)>=0);   /* 值里没有更深一层的设计器 → 整槽覆盖（C11 6.7.9p19） */
            d->used=1;                       /* 本层设计器已消费 */
            ck=k; cp=0;
        } else {
            if(selfi>=0&&!(adt&&type_kind(adt)==TY_ARRAY)&&!sd){
                char*tn=ty_print(adt);
                cx_errorf("L%d: error: braces around scalar initializer of '%s' contain a designator\n",
                        cur()->line,tn?tn:"?");
                free(tn); free(vals); free(slot); free(ovr); return;
            }
            val=item; k=ck;
            /* 整体项落在槽中间：留在本槽，展开器按 init_slot_place 落到从 cp 开始的子对象（不再先关掉当前槽） */
        }
        vals[i]=val; slot[i]=k;
        if(k>maxk) maxk=k;
        ck=k; cursor_step(adt,&ck,&cp,val);
    }
    if(maxk>=65536){
        fprintf(stderr,"error: designated initializer expands to too many elements (>65536)\n"); exit(1);
    }
    { int nk=maxk+1;
      ent=calloc((size_t)nk,sizeof(Node**)); ecap=calloc((size_t)nk,sizeof(int));
      ene=calloc((size_t)nk,sizeof(int)); out=calloc((size_t)nk,sizeof(Node*));
      if(!ent||!ecap||!ene||!out) init_oom("设计器槽表");
      for(int i=0;i<ni;i++){                  /* 槽表：每槽的条目按列表顺序 */
          int k=slot[i]; void*g;
          if(ovr[i]){ free(ent[k]); ent[k]=NULL; ecap[k]=0; ene[k]=0; }   /* 整槽覆盖：丢弃本槽之前的条目 */
          if(ene[k]>=ecap[k]){
              g=grow(ent[k],&ecap[k],ene[k],sizeof(Node*));
              if(!g) init_oom("槽条目");
              ent[k]=(Node**)g;
          }
          ent[k][ene[k]]=vals[i]; ene[k]++;
      }
      for(int k=0;k<nk;k++){
          Type*st=view_slot(adt,k);
          if(!ene[k]){ out[k]=init_hole(st,skip); continue; }
          if(ene[k]==1){
              out[k]=ent[k][0];
              if(out[k]->k==N_INITLIST) init_desugar_h(st,out[k],skip);   /* 子列表 / 包装：按槽类型继续脱糖 */
              free(ent[k]);
          } else {
              Node*M=nnew(N_INITLIST);       /* 同一子对象的多项（更细粒度的再初始化、省花括号的续接）并成它的列表 */
              M->lx->items=ent[k]; M->lx->nitems=ene[k];
              init_desugar_h(st,M,skip);
              out[k]=M;
          }
      }
    }
    free(ecap); free(ene); free(vals); free(slot); free(ovr);
    free(n->lx->items);
    n->lx->items=out; n->lx->nitems=maxk+1;
    if(selfi>=0) SYM.DESG[selfi].used=1;             /* 本列表已是纯位置列表 */
}
/* union 层（ADR-52 §4.5）：只进入一个成员。同一成员的项按列表顺序各发一个成员跳转项（numw = 成员下标 + 1，
 * 展开器直接落到该成员）；位置项续进当前跳转项。设计器换成员时前一个成员的初始化整个作废（U5）。
 * 不给别的成员补零；成员耗尽后的位置项是多余项，丢弃。成员之下空位不写。
 * 纯位置列表且项数不超过首成员容量时原样返回（与现版一致）。 */
static void init_desugar_union(Type*adt,StructDef*sd,Node*n,int selfi){
    int ni=n->lx->nitems, nout=0, cur=0, filled=0, cap=slot_cap(adt,0), jcap=0;
    Node*J=NULL;
    Node**out=malloc(sizeof(Node*)*(size_t)(ni?ni:1));
    if(!out) init_oom("union 初始化列表");
    for(int i=0;i<ni;i++){
        Node*item=n->lx->items[i],*val; Type*mt; void*g;
        int di=desg_of(item); Desg*d=di<0?NULL:&SYM.DESG[di];
        if(i==0&&selfi>=0) d=&SYM.DESG[selfi];       /* 本列表自身是包装：第 0 项整体是它的内容 */
        if(d){
            int mi; char*tn;
            if(d->is_member==1){
                mi=init_member_index(adt,d->name);
                if(mi<0){
                    tn=ty_print(adt);
                    cx_errorf("L%d: error: unknown field '%s' in initializer of '%s'\n",d->line,d->name?d->name:"?",tn?tn:"?");
                    free(tn); free(out); return;
                }
            } else if(d->is_member==2) mi=view_slot_mi(sd,d->index);
            else {
                tn=ty_print(adt);
                cx_errorf("L%d: error: array designator used on non-array type '%s'\n",d->line,tn?tn:"?");
                free(tn); free(out); return;
            }
            val=(d==&SYM.DESG[selfi]&&i==0)?item:d->item->lx->items[0];   /* 项级设计器才拆一层包装 */
            if(cur!=mi&&nout>0) nout=0;      /* U5：设计器换成员 → 前一个成员的初始化整个作废
                                                （C11 6.7.9p19 同一子对象的覆盖；同宽成员上与「后写覆盖」同值） */
            mt=slot_adt(sd,mi);
            if(val->k==N_INITLIST){ J=val; jcap=val->lx->nitems; }   /* 列表值：它自己就是该成员的列表 */
            else {
                J=nnew(N_INITLIST); jcap=1;
                J->lx->items=malloc(sizeof(Node*));
                if(!J->lx->items) init_oom("union 成员列表");
                J->lx->items[0]=val; J->lx->nitems=1;
            }
            J->numw=(tri_wide)mi+1; cur=mi; out[nout++]=J;
            cap=agg_cap(mt); if(cap<1) cap=1;
            filled=init_slot_place(mt,0,0,val,NULL,NULL,NULL);   /* 按初始化式实际占掉的叶子算（与展开器同一判法） */
            d->used=1;
        } else {
            int whole, np;
            if(!J){                          /* 还没有设计器：位置项进首成员 */
                cur=0; J=nnew(N_INITLIST); J->numw=1; jcap=0; out[nout++]=J;
            }
            mt=slot_adt(sd,cur); val=item;
            np=init_slot_place(mt,0,filled,val,NULL,NULL,&whole);
            if(filled>=cap||(whole&&filled>0)) continue;     /* 多余项 */
            g=grow(J->lx->items,&jcap,J->lx->nitems,sizeof(Node*));
            if(!g) init_oom("union 成员列表");
            J->lx->items=(Node**)g;
            J->lx->items[J->lx->nitems]=val; J->lx->nitems++;
            filled=np;
        }
    }
    for(int i=0;i<nout;i++) init_desugar_h(slot_adt(sd,(int)out[i]->numw-1),out[i],1);
    free(n->lx->items);
    n->lx->items=out; n->lx->nitems=nout;
    if(selfi>=0) SYM.DESG[selfi].used=1;
}
static void init_desugar(Type*adt,Node*n){ init_desugar_h(adt,n,0); }
/* 位置项的顺延目标（C11 6.7.9p17：位置项初始化"前一项之后"的下一个子对象）是一层**帧栈**：设计器链之后
 * 的位置项先续接到最内层，内层耗尽（光标越过本层最后一个槽）就向外弹一层继续（`{ .p.y = 1, 4 }` 的 4 落到
 * p 之后的成员；`{ [1][1]=5, [0][0]=1, 2 }` 的 2 落到 [0][1]；union 层选中成员之后即耗尽）。帧 = 该层的
 * 包装列表 + 所在类型 + 叶子光标。链经过的每一层一帧（成员在匿名组里时路径穿过匿名层）；最外层不占栈位。 */
#define INIT_FR_MAX 40
#define INIT_LV_MAX 96                        /* 链经过的层数上限（设计器步数 + 穿过的匿名层） */
typedef struct { Node *list; Type *adt; int k; int p; } InitFr;
typedef struct { int kind; const char*name; int idx; Type *lt; int slot; Node *wrap; } InitLv;
static Node* parse_init_item(Type*adt,int*ck,int*cp,InitFr*fr,int*nfr){
    int ln=cur()->line;
    Node*val,*raw;
    InitLv*lv; int nl=0,nst=0; Type*cadt;
    if(!at(".")&&!at("[")){
        Type*svadt=SYM.INIT_TY_ADT;
        Node*it;
        SYM.INIT_TY_ADT=view_slot(adt,*ck);   /* 位置项的期望类型 = 光标所在槽 */
        it=parse_initval(); SYM.INIT_TY_ADT=svadt;
        cursor_step(adt,ck,cp,it);
        return it;
    }
    lv=malloc(sizeof(InitLv)*INIT_LV_MAX);    /* 堆上分配：不给每个初始化项增加栈帧（guest 栈小） */
    if(!lv) init_oom("设计器链");
    cadt=adt;
    while(at(".")||at("[")){
        if(nst>=32){ free(lv); fprintf(stderr,"L%d: error: designator chain too deep (>32)\n",ln); exit(1); }
        if(nl>=INIT_LV_MAX){ free(lv); fprintf(stderr,"L%d: error: initializer designator path too deep (>%d)\n",ln,INIT_LV_MAX); exit(1); }
        if(accept(".")){
            StructDef*csd; int mi;
            if(!atk(TK_ID)){ cx_errorf("L%d: error: expected member name after '.' in initializer\n",ln); free(lv); return nnew(N_ERR); }
            {   const char*mn=cur()->s; take();
                csd=struct_of(cadt); mi=csd?init_member_index(cadt,mn):-1;   /* 成员存在性走语义谓词 */
                if(!cadt||mi<0){
                    cx_errorf("L%d: error: unknown field '%s' in initializer%s\n",ln,mn,cadt?"":" (braced scalar has no members)");
                    free(lv); return nnew(N_ERR);
                }
                /* 匿名层：成员在匿名组里 → 本层记「槽设计器」（匿名聚合体没有名字），进组再找，
                 * 直到它是该层的普通成员 */
                while(csd&&csd->m[mi].anon){
                    if(nl>=INIT_LV_MAX){ free(lv); fprintf(stderr,"L%d: error: initializer designator path too deep (>%d)\n",ln,INIT_LV_MAX); exit(1); }
                    lv[nl].kind=2; lv[nl].name=NULL; lv[nl].idx=view_mslot(csd,mi); lv[nl].lt=cadt; lv[nl].slot=lv[nl].idx; nl++;
                    cadt=csd->anon_adt[csd->m[mi].anon-1]; csd=struct_of(cadt); mi=init_member_index(cadt,mn);
                }
                lv[nl].kind=1; lv[nl].name=mn; lv[nl].idx=0; lv[nl].lt=cadt; lv[nl].slot=view_mslot(csd,mi); nl++;
                cadt=csd->m[mi].adt;
            }
            nst++;
        } else {
            Node*e; tri_wide v=0;
            take();
            e=parse_expr();
            if(!const_eval(e,&v)||v<0){
                cx_errorf("L%d: error: array designator index must be a non-negative integer constant\n",ln);
                free(lv); return nnew(N_ERR);
            }
            expect("]");
            if(!(cadt&&type_kind(cadt)==TY_ARRAY)){
                char*tn=ty_print(adt);   /* 诊断文本：走打印唯一出口，不入产物 */
                cx_errorf("L%d: error: array designator used on non-array type '%s'\n",ln,tn?tn:"?");
                free(tn); free(lv); return nnew(N_ERR);
            }
            {   int cnt=(int)type_array_len(cadt);   /* 语义维度（与类型串首维同值；空维度 = -1 不查） */
                if(cnt>0&&v>=cnt){
                    cx_errorf("L%d: error: array designator index %lld exceeds array bounds (%d)\n",ln,(long long)v,cnt);
                    free(lv); return nnew(N_ERR);
                }
            }
            lv[nl].kind=0; lv[nl].name=NULL; lv[nl].idx=(int)v; lv[nl].lt=cadt; lv[nl].slot=(int)v; nl++;
            cadt=type_base(cadt);
            nst++;
        }
    }
    expect("=");
    { Type*svadt=SYM.INIT_TY_ADT;
      SYM.INIT_TY_ADT=cadt; val=parse_initval(); SYM.INIT_TY_ADT=svadt; }
    raw=val;                                  /* 链最内层的初始化式 */
    for(int i=nl-1;i>=0;i--){                 /* 一层一个包装，由内到外；包装自身的设计器 = 该层选中的子对象 */
        Node*w=nnew(N_INITLIST);
        w->lx->items=malloc(sizeof(Node*));
        if(!w->lx->items) init_oom("设计器包装");
        w->lx->nitems=1; w->lx->items[0]=val;
        desg_add(w,lv[i].kind,lv[i].name,lv[i].idx,ln);
        val=w; lv[i].wrap=w;
    }
    /* 调用方的光标：最外层包装是整体项，落在链首所选槽之后；链只有一层时按初始化式本身推进 */
    *ck=lv[0].slot; *cp=0; cursor_step(adt,ck,cp,nl==1?raw:lv[0].wrap);
    /* 帧：第 1..nl-1 层各一帧（内层在后），光标落在该层被选中的槽之后；最内层按初始化式本身推进
     * （叶子项落进聚合体成员 → 还能在它内部续接） */
    *nfr=0;
    /* 定长表纪律：帧栈满 = 硬报错，不静默丢帧（丢了最内层的帧，续接项会写给外层，静默算错——
     * 实测：匿名 struct 嵌套 41 层、`{ .v = 1, 2 }` 曾编出 w = 0）。帧数 = 链经过的层数 − 1。 */
    if(nl-1>INIT_FR_MAX){
        cx_errorf("L%d: error: designator nesting depth exceeds %d\n",ln,INIT_FR_MAX+1);
        free(lv); return nnew(N_ERR);
    }
    for(int i=1;i<nl;i++){
        InitFr*cf=&fr[i-1];
        cf->list=lv[i].wrap; cf->adt=lv[i].lt; cf->k=lv[i].slot; cf->p=0;
        cursor_step(cf->adt,&cf->k,&cf->p,i==nl-1?raw:lv[i].wrap);
        (*nfr)++;
    }
    free(lv);
    return val;
}

/* initlist or expr（嵌套初始化器也受 AST_DEPTH_MAX 约束） */
static Node* parse_initval(void){
    /* M3-04-2c：DESG 条目键是初始化项 Node*，只在本次顶层初始化内有效。
       最外层进入时清空上一组（嵌套列表走 EDEPTH>0，不会误清外层尚未消费的条目）。 */
    if(SYM.EDEPTH==0) SYM.NDESG=0;
    if(++SYM.EDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"initializer nesting too deep (>%d)\n",AST_DEPTH_MAX); exit(1); }
    Node*n=parse_initval_r(); SYM.EDEPTH--; return n;
}
static Node* parse_initval_r(void){
    if(accept("{")){
        Node*n=nnew(N_INITLIST); int cap=0;
        Type*ladt=SYM.INIT_TY_ADT; int curk=0, curp=0;   /* 本层的叶子光标 */
        InitFr fr[INIT_FR_MAX]; int nfr=0;   /* 位置项的续接帧栈（最内层 = fr[nfr-1]） */
        if(!at("}")){
            for(;;){
                /* 先弹掉已耗尽的内层帧（`.p.y = 1, 4`：y 是 p 的末成员 → 4 属于外层；union 层选中成员后即耗尽） */
                while(nfr>0&&fr[nfr-1].k>=view_nslot(fr[nfr-1].adt)) nfr--;
                if(nfr>0&&!at(".")&&!at("[")){
                    /* 链式设计器之后的位置项：续接到最内层未耗尽的帧 */
                    InitFr*cf=&fr[nfr-1];
                    int icap=cf->list->lx->nitems;
                    Node*it; Type*svadt;
                    cf->list->lx->items=grow(cf->list->lx->items,&icap,cf->list->lx->nitems,sizeof(Node*));
                    svadt=SYM.INIT_TY_ADT;
                    SYM.INIT_TY_ADT=view_slot(cf->adt,cf->k);
                    it=parse_initval(); SYM.INIT_TY_ADT=svadt;
                    cf->list->lx->items[cf->list->lx->nitems]=it; cf->list->lx->nitems++;
                    cursor_step(cf->adt,&cf->k,&cf->p,it);
                } else {
                    n->lx->items=grow(n->lx->items,&cap,n->lx->nitems,sizeof(Node*));
                    n->lx->items[n->lx->nitems]=parse_init_item(ladt,&curk,&curp,fr,&nfr); n->lx->nitems++;                }
                if(!accept(",")) break;
                if(at("}")) break;            /* 尾逗号 */
            }
        }
        expect("}");
        init_desugar(ladt,n);                 /* 指定初始化器 → 位置列表（无设计器则原样） */
        return n;
    }
    return parse_expr();
}

static Node* parse_decl_nosemi(void);   /* for(init) 用：声明不吃分号 */
/* volatile 说明符落到 Type ADT（2026-12-04：此前 volatile 关键字直接解析失败）。
 * 指针类型限定的是被指对象（volatile T *p），其余限定对象自身。驻留：同一
 * 基类型 + 限定复用同一 Type（type_same 比较 quals，兼容判定不丢限定符）。 */
static Type *type_apply_volatile(Type *t){
    if(!t) return t;
    if(type_kind(t)==TY_PTR){
        Type *b=type_base(t);
        Type *qb=type_qualified(CX.types,b,TQ_VOLATILE);
        return qb==b ? t : type_ptr(CX.types,qb,type_quals(t));
    }
    return type_qualified(CX.types,t,TQ_VOLATILE);
}
static void vol_param_add(Node*fn,int idx){
    if(SYM.NVOLP>=SYM.CAPVOLP){            /* 定长表超限纪律：超限检测 + 动态扩容，不静默丢条 */
        int nc=SYM.CAPVOLP?SYM.CAPVOLP*2:128;
        VolParam*nv=realloc(SYM.VOLP,(size_t)nc*sizeof(VolParam));   /* 元素非指针宽：手写 realloc，不走 GROW */
        if(!nv){ fprintf(stderr,"trirv_cc: out of memory（volatile 形参表）\n"); exit(125); }
        SYM.VOLP=nv; SYM.CAPVOLP=nc;
    }
    SYM.VOLP[SYM.NVOLP].fn=fn; SYM.VOLP[SYM.NVOLP].idx=idx; SYM.NVOLP++;
    if(SYM.NVOLP>SYM.VOLP_PEAK) SYM.VOLP_PEAK=SYM.NVOLP;
}
/* M3-04-2a：函数下降完即删本函数的 VOLP 条目（键=常驻 N_FUNC；只有 gen_func 消费）。 */
static void volp_drop_fn(Node*fn){
    int w=0;
    for(int i=0;i<SYM.NVOLP;i++) if(SYM.VOLP[i].fn!=fn) SYM.VOLP[w++]=SYM.VOLP[i];
    SYM.NVOLP=w;
}
static int vol_param_of(Node*fn,int idx){
    for(int i=0;i<SYM.NVOLP;i++) if(SYM.VOLP[i].fn==fn&&SYM.VOLP[i].idx==idx) return 1;
    return 0;
}
static void alnd_add(Node*fn,int idx,int align){
    /* 定长表超限纪律（DEF-ALND-01，2026-12-11）：与 VOLP 同法——超限检测 + 动态扩容，
     * 不静默丢条。旧 `if(NALND<256)` 让第 257 个起的局部 static 静默退回默认对齐。 */
    if(SYM.NALND>=SYM.CAPALND){
        int nc=SYM.CAPALND?SYM.CAPALND*2:256;
        AlignDecl*nv=realloc(SYM.ALND,(size_t)nc*sizeof(AlignDecl));   /* 元素非指针宽：手写 realloc，不走 GROW */
        if(!nv){ cx_errorf("internal: _Alignas side table out of memory\n"); return; }
        SYM.ALND=nv; SYM.CAPALND=nc;
    }
    SYM.ALND[SYM.NALND].decl=fn; SYM.ALND[SYM.NALND].idx=idx; SYM.ALND[SYM.NALND].align=align; SYM.NALND++;
    if(SYM.NALND>SYM.ALND_PEAK) SYM.ALND_PEAK=SYM.NALND;
}
static int alnd_of(Node*fn,int idx){
    for(int i=0;i<SYM.NALND;i++) if(SYM.ALND[i].decl==fn&&SYM.ALND[i].idx==idx) return SYM.ALND[i].align;
    return 0;
}
/* 2026-12-05 省堆：声明符数组按实际个数收缩。parse_decl 按 64 槽预分配
   （4 数组 × 576 tryte），而一条声明通常只有 1–2 个声明符——自编译 1,945 条
   局部声明常驻 4.6M tryte（解析完成时活跃堆的 15%）。所有读取都以 ndecls 为界
   （ast_release 释放的也是收缩后的指针）。做成独立函数：parse_decl 不新增局部
   变量（见 parse_vla_decl 前的注意事项）。guest 的 realloc = malloc+copy+free，
   腾出的整块正好被下一条声明的预分配复用。 */
static void decl_fit(Node *n){
    int k=n->dx->ndecls>0?n->dx->ndecls:1;
    n->dx->dnames    =realloc(n->dx->dnames,    sizeof(char*)*(size_t)k);
    n->dx->dtypes    =realloc(n->dx->dtypes,    sizeof(char*)*(size_t)k);
    n->dx->dtypes_adt=realloc(n->dx->dtypes_adt,sizeof(Type*)*(size_t)k);
    n->dx->dinit     =realloc(n->dx->dinit,     sizeof(Node*)*(size_t)k);
}
/* S4/e：指针对象的初始化式是**非常量的整数表达式**时报错（C11 6.7.9p11：必须是指针类型或空指针
 * 常量）。在册缺口 `int *q = (int){7};`（标量复合字面量此前照收、q 指向地址 7）与忘写 & 的
 * `int *p = a;`、`(long)&a` 都在这里拦。只报能证明是整数的形态：标量复合字面量 / 强转到整数类型 /
 * 类型已知的整数变量——调用、函数名等在这台编译器里类型推断按 int 兜底，据此报会误拒函数名初始化
 * 函数指针。**整数常量照收**：`int *p = 500;` 是裸地址扩展（clang 报错），既有契约与用例依赖它，
 * 要收紧须同步改那些用例。数组的花括号初始化不在此查（逐元素路径在代码生成期）。 */
static Global* global_find(const char*name);   /* 定义在后；这里查全局变量的类型 */
/* 类型图里任一层是指针（= 原先「类型串里出现 '*'」）：本层、数组的元素、函数的返回类型与形参。
 * M3-3b B4-a：强转后调用的判定、块内 / 文件作用域纯类型声明的判定、常量折叠 N_CAST 也走它。 */
static int ty_has_ptr(Type *t){
    int i;
    if(!t) return 0;
    if(type_kind(t)==TY_PTR) return 1;
    if(type_kind(t)==TY_ARRAY) return ty_has_ptr(type_base(t));
    if(type_kind(t)==TY_FUNC){
        if(ty_has_ptr(type_ret(t))) return 1;
        for(i=0;i<type_nparams(t);i++) if(ty_has_ptr(type_param(t,i))) return 1;
    }
    return 0;
}
static void ptr_init_check(Type *dt,Node*init,int line){
    Type*t; tri_wide v=0; int k, certain;
    if(!init||!ty_has_ptr(dt)||init->k==N_INITLIST||init->k==N_STR) return;
    certain=init->k==N_COMPOUND||init->k==N_CAST||(init->k==N_VAR&&(ptype_is_param(init->s)||global_find(init->s)));
    t=expr_type_adt(init); k=t?type_kind(t):TY_ERROR;
    if(!certain||!((k>=TY_BOOL&&k<=TY_ULLONG)||k==TY_ENUM||k==TY_BITINT)) return;
    if(const_eval(init,&v)) return;          /* 整数常量（含空指针常量 0）：照收 */
    {   char *dtn=ty_print(dt);              /* 诊断文本走打印唯一出口（与原先直接打印类型串逐次相同，探针 6） */
        const char *dname=dtn?dtn:"?";
        cx_errorf("L%d: error: incompatible integer to pointer conversion initializing '%s' with an expression of type '%s'\n",
            line,dname,type_to_string(t)); /* TRV-TY-EXEMPT: intptr-diag int→ptr 转换诊断打印 C4 */
        free(dtn); }
}
static Node* parse_decl(void){
    /* 声明: type name[=init], name[=init], ... ; */
    if(at("typedef")){
        /* 块作用域 typedef（C11 6.7.8p4）：与顶层同一套声明符文法（M2-3a B1）——函数指针
         * typedef int (*F)(int);、函数类型 typedef int F(int);（别名登记 TY_FUNC）、数组别名
         * typedef int A[3];、多声明符 typedef int *P, (*FP)(void);。别名进统一表（SK_TYPEDEF）。
         * 出错返回毒化节点：错误已报，记号停在出错处，由语句层同步。 */
        Type *tadt=NULL, *tldt=NULL;      /* 说明符的语义类型 / 布局类型 */
        int td_nstars=0;
        char *real;
        take();
        char ltbase[256];                 /* 吸收星号之前的说明符串：其余声明符的基类型 */
        real=parse_type_adt(&tadt,&tldt,&td_nstars,ltbase);
        Type *ltbase_adt=type_peel_ptr(tadt,td_nstars);
        Type *ltbase_ldt=type_peel_ptr(tldt,td_nstars);
        int ltb_first=1;
        for(;;){
            DclInfo ltdi;
            Type *db=ltb_first?tadt:ltbase_adt, *db_l=ltb_first?tldt:ltbase_ldt;
            if(!decl_parse_dcl(db,db_l,0,0,&ltdi)) return nnew(N_ERR);
            if(!strcmp(ltb_first?real:ltbase,"auto")){
                cx_errorf("L%d: error: 'auto' cannot be used in a typedef\n",cur()->line);
            }
            ltypedef_add(ltdi.name,ltdi.fty?ltdi.fty:ltdi.type,ltdi.ltype);
            if(!accept(",")){
                if(!SYM.DECL_KEEP_SEMI) expect(";");
                return nnew(N_BLOCK);
            }
            ltb_first=0;
        }
    }
    Type *ty_adt=NULL;                    /* 说明符的语义类型（M2-3a B1） */
    Type *ty_ldt=NULL;                    /* 说明符的布局类型（M2-3b C1）：声明符文法打印类型串用 */
    int ty_nstars=0;                      /* 类型名之后吸收的星号个数（首声明符的 '*' 已并入 ty） */
    char base[256];
    char*ty=parse_type_adt(&ty_adt,&ty_ldt,&ty_nstars,base);
    if(!*ty){                                   /* S4：类型串为空 = 此处已报错 */
        while(!at(";")&&!atk(TK_EOF)){
            LEX.IPOS++;
        }
        return nnew(N_BLOCK);
    }
    if(at(";")&&SYM.LAST_TYPE_TAGGED&&!ty_has_ptr(ty_adt)&&!(ty_adt&&type_kind(ty_adt)==TY_ARRAY)){   /* M3-3b B4-a：语义判定（原：类型串不含 '*' 与 '['） */
        /* 块内纯类型声明（无声明符）：struct S; / struct S { … }; / union U { … }; /
         * enum E { … };——只声明标签（与枚举常量），不产生语句。此前被当成缺声明符报错
         * （改动前基准即如此；三列差分同源探针挖出）。 */
        if(!SYM.DECL_KEEP_SEMI) take();
        return nnew(N_BLOCK);
    }
    int is_static=SYM.LAST_TYPE_STATIC;
    int is_volatile=SYM.LAST_TYPE_VOLATILE;
    int dalign=SYM.LAST_TYPE_ALIGN;          /* C11 _Alignas：局部 static 生效；其余见下 */
    int dis_auto=is_auto_t(ty_adt);     /* C23 auto：逐声明符用初始化式推导；C3 语义判定 */
    char*auto_first=NULL;                /* 首个声明符的推导结果：同一声明须一致 */
    Type*auto_first_adt=NULL;            /* C3：推导一致性按 adt（type_same），串留诊断 */
    int dconstexpr=SYM.LAST_TYPE_CONSTEXPR;  /* C23 constexpr：初始化式必须是常量表达式 */
    /* base = ty 去掉类型名之后吸收的那几个 '*'：后续声明符各自的星号独立叠加
     * （int *a, *b 的 b 也是 int*；若叠加则会错成 int**）。别名自带的星号留在 base 里
     * （typedef char *strp; strp a, b; 的 b 也是 strp——此前被剥成 char）。
     * base_adt0 = 对应的语义类型（M2-3a B1）。 */
    Type *base_adt0=type_peel_ptr(ty_adt,ty_nstars);
    Type *base_ldt0=type_peel_ptr(ty_ldt,ty_nstars);   /* 对应的布局类型 */
    Node*n=nnew(N_DECL);
    n->dx->is_static=is_static;
    n->dx->dnames=malloc(sizeof(char*)*64);
    n->dx->dtypes=malloc(sizeof(char*)*64);
    n->dx->dtypes_adt=malloc(sizeof(Type*)*64);
    n->dx->dinit =malloc(sizeof(Node*)*64);
    do{
next_declarator:                    /* DEF-DECL-MIX-01：混写的函数声明符之后，继续解析下一个声明符 */
        char*dty=NULL, *name=NULL;
        int had_empty=0, adt_ok=0, nst=0, ndim=0;
        Type *dadt=NULL;                     /* 声明符的语义类型（函数指针带签名）；没有就是 NULL */
        Type *base_adt=n->dx->ndecls==0?ty_adt:base_adt0;
        /* 说明符是函数类型别名时不交给简单声明符解析器：它认不出「函数的数组」是非法类型
           （typedef int F(int); F a[2]; 曾被静默收成数组），交给下面的文法报错。 */
        if(CX.types && base_adt && type_kind(base_adt)!=TY_FUNC)
            adt_ok=parse_decl_simple_adt(base_adt,&dty,&name,&had_empty,&dadt);
        if(!adt_ok){
        /* 首声明符的星号已在 parse_type 并入 ty；后续声明符从 base 起步。语义类型同步按构造给出
           （M2-3b C1-2）：星号、数组维度依次套在说明符类型上，登记处不再从布局串反推。 */
        dadt=n->dx->ndecls==0?ty_adt:base_adt0;
        if(n->dx->ndecls==0) dty=ty;
        else {
            /* 坑实录（ASAN stack-use-after-scope 抓获）：base 是本函数栈缓冲，
               裸存进 AST（n->dtypes）返回即悬垂——多声明符局部（int i, dp, j;
               的 dp/j）后来读 ty 时踩栈残留，症状随负载漂移（『address of
               register-allocated local』随机假错，batch_musl 间歇红）。
               修复 = strdup；首声明符 ty 已是 parse_type 的堆串无需处理。 */
            dty=strdup(base);
            while(at("*")){ take(); nst++;
                char buf[256]; snprintf(buf,sizeof(buf),"%s*",dty);
                dty=strdup(buf);
                if(dadt) dadt=type_ptr(CX.types,dadt,0);
            }
            while(accept_qual()){ }       /* int a, * restrict b; */
        }
        /* 括号嵌套 / 函数后缀 / 函数类型别名的声明符（M2-3a B1）：递归下降文法 decl_parse_dcl。
           之后与简单声明符走同一段收尾（初始化式、auto / constexpr、登记、_Alignas），',' 之后可以接着声明
           别的名字。此前这里是字面匹配 ( * 名 ) 之后直接 return：签名丢弃、类型记 "int*"。 */
        int via_gram=0;
        if(at_complex_declarator()||(base_adt&&type_kind(base_adt)==TY_FUNC&&!fn_alias_direct())){
            DclInfo di;
            Type *gb=base_adt, *gl=n->dx->ndecls==0?ty_ldt:base_ldt0;
            int gk;
            for(gk=0;gk<nst;gk++){ if(gb) gb=type_ptr(CX.types,gb,0); if(gl) gl=type_ptr(CX.types,gl,0); }
            if(!decl_parse_dcl(gb,gl,0,0,&di)) return nnew(N_ERR);
            if(di.fty){
                cx_errorf("L%d: error: '%s' is declared as a function type; declare a pointer (*name) or use a typedef\n",
                          cur()->line,di.name?di.name:"?");
                return nnew(N_ERR);
            }
            name=(char*)di.name; dty=di.lty;
            dadt=di.type;                        /* 空首维的回填见下（只换最外层的长度） */
            via_gram=1;
        }
        if(!via_gram){
        name=take_name(cur()->line);
        if(at("(")){                       /* 块内函数原型：extern T f(...); */
            int dp=0;
            do{ if(at("("))dp++; else if(at(")"))dp--;
                else if(atk(TK_EOF)) break; take(); }while(dp>0);
            /* DEF-DECL-MIX-01：同一声明里混写的函数声明符（int *p, f(void);）。
               块内原型不登记（与既有单条块内原型同口径——调用按名字直发），**不降级成错误**；
               已解析的对象声明符必须保留：此前这里无条 return，把它们静默丢掉了
               （`int a, f(void);` 之后用 a 报 undeclared——明拒还能看见，静默丢声明更坏）。 */
            if(n->dx->ndecls>0) declmix_partial++;      /* 混写的降级计数（不是错误） */
            if(at(",")){ take(); goto next_declarator; }
            if(!SYM.DECL_KEEP_SEMI) expect(";");
            if(n->dx->ndecls==0) return nnew(N_BLOCK);  /* 纯原型：不产生语句 */
            return n;
        }
        /* 数组维度并入类型: int a[100] -> "int[100]"；语义类型同序外套（dims_fold） */
        had_empty=0;
        Dims dd; dims_init(&dd);
        for(;;){
            if(at("[")) ndim++;
            /* 声明符之后的属性可夹在维度之间：int x [[maybe_unused]]; int y[3] [[attr]] [4] */
            if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }
            if(!at("[")) break;
            take(); char cnt[32]=""; 
            if(!at("]")) array_dim_text(cnt,sizeof(cnt)); else had_empty=1;  /* [] 空维度 */
            expect("]");
            if(!strcmp(cnt,"0")){ if(!had_empty){ cx_errorf(  /* 0.1.1c F8e */
                "zero-size array\n"); } }
            dims_push(&dd,*cnt?(long long)atoi(cnt):-1);
            char buf[256]; snprintf(buf,sizeof(buf),"%s[%s]",dty,cnt);
            dty=strdup(buf);                 /* 按实际长度分配（此前 malloc(256)） */
        }
        if(dadt&&dd.n) dadt=dims_fold(dadt,dd.v,dd.n);
        dims_free(&dd);
        }
        }
        /* 首声明符名字后面既没有星号也没有维度（int x; / F f;）：说明符的类型就是它的类型——三条路
           （简单声明符解析器 / 文法 / 旧循环）都从说明符的语义类型起步，别名是函数指针时签名由此保住。 */
        { Type *ibad=incomplete_agg(dadt);              /* 对象类型必须完整（C11 6.7p7）；按语义类型判（M3-3b B3-a） */
          if(ibad){
            char *ib=ty_print(ibad);
            cx_errorf("L%d: error: variable '%s' has incomplete type '%s'\n",cur()->line,name?name:"?",ib?ib:"?"); free(ib);
          } }
        Node*init=NULL;
        if(accept("=")){ SYM.INIT_TY_ADT=dadt; init=parse_initval(); SYM.INIT_TY_ADT=NULL; }
        if(init) init=unwrap_char_str(init,dadt?type_is_char_array(dadt)      /* char s[] = {"abc"} */
                     :spec_is_char_array(n->dx->ndecls==0?ty_adt:base_adt0,
                                         n->dx->ndecls==0?ty_nstars:nst,ndim));
        ptr_init_check(dadt,init,cur()->line);
        if(dis_auto){
            /* C23 10.37：auto 的类型 = 初始化式的类型（去掉顶层限定；数组/函数类型不可）。
             * 每个声明符各自推导：`auto a = 1, b = &a;`。 */
            int aln=cur()->line;
            if(!init){
                cx_errorf("L%d: error: 'auto' requires an initializer\n",aln); break;
            }
            if(init->k==N_INITLIST){
                cx_errorf("L%d: error: cannot deduce 'auto' from a braced initializer list\n",aln);
            }
            Type*it=expr_type_adt(init);
            if(!it){
                cx_errorf("L%d: error: cannot deduce the type of initializer for 'auto' '%s'\n",
                        aln,name?name:"?"); it=type_basic(CX.types,TY_INT);
            }
            if(type_kind(it)==TY_ARRAY) it=type_ptr(CX.types,type_base(it),0);   /* 数组→指针 */
            else if(type_kind(it)==TY_FUNC) it=type_ptr(CX.types,it,0);          /* 函数→指针 */
            if(type_kind(it)==TY_ARRAY||type_kind(it)==TY_FUNC){
                cx_errorf("L%d: error: 'auto' '%s' deduced as %s type, which is not allowed\n",
                        aln,name?name:"?",type_kind(it)==TY_ARRAY?"array":"function");
            }
            { Type*ut=type_kind(it)<TY_PTR?type_basic(CX.types,type_kind(it)):it;   /* 基本类型去顶层限定 */
              char*ds=ty_print(ut);
              if(!ds){
                  cx_errorf("L%d: error: unsupported deduced type for 'auto' '%s'\n",aln,name?name:"?"); dty=strdup("int");
              }
              else { dty=strdup(ds); free(ds); }
              dadt=ut; }                        /* auto 的语义类型 = 推导出的类型 */
            if(auto_first_adt&&!type_same(auto_first_adt,dadt)){
                cx_errorf("L%d: error: 'auto' deduced as '%s' in one declarator and as '%s' in another\n",
                        aln,auto_first,dty);
            }
            if(!auto_first){ auto_first=dty; auto_first_adt=dadt; }
        }
        if(dconstexpr){
            /* C23 constexpr 对象：初始化式必须是整型/地址常量表达式（浮点常量本编译器不支持） */
            int cln=cur()->line;
            if(!init){
                cx_errorf("L%d: error: constexpr variable '%s' requires an initializer\n",
                        cln,name?name:"?"); break;
            }
            if(init->k!=N_STR&&init->k!=N_INITLIST){
                tri_wide cv=0;
                if(!const_eval(init,&cv)&&!(init->k==N_UN&&!strcmp(init->s,"&"))){
                    cx_errorf("L%d: error: constexpr variable '%s' must be initialized by a"
                            " constant expression\n",cln,name?name:"?");
                }
                if(init->k!=N_UN) cexpr_add(name,cv);   /* 地址常量不进值表 */
            } else if(init->k==N_INITLIST){
                cx_errorf("L%d: error: constexpr variable '%s' of aggregate type is not yet supported\n",
                        cln,name?name:"?");
            }
        }
        if(had_empty){
            /* 空第一维：C 语义由初始化器推断（本地 char s[]="abc" 面）。回填后的语义类型 = 把最外层的
               不完整数组换成推断出的元素个数 */
            int n=0;
            if(init&&init->k==N_STR) n=init->slen;      /* slen 含结尾 NUL（词法层口径）；此前多算一个元素，sizeof 偏大（M2-3a B3） */
            else if(init&&init->k==N_INITLIST) n=init->lx->nitems;
            if(n<=0){ fprintf(stderr,"UNSUPPORTED: 本地空数组需带初始化器\n"); exit(2); }
            if(dadt&&type_kind(dadt)==TY_ARRAY&&type_array_len(dadt)<0)
                dadt=type_array(CX.types,type_base(dadt),n,0);
            char tmp[256]; snprintf(tmp,sizeof(tmp),"%s",dty);
            char *br=strchr(tmp,'['), *cl=br?strchr(br,']'):NULL;
            char buf2[320];
            if(br&&cl){ *br=0; snprintf(buf2,sizeof(buf2),"%s[%d]%s",tmp,n,cl+1); }
            else snprintf(buf2,sizeof(buf2),"%s[%d]",tmp,n);
            dty=strdup(buf2);
        }
        n->dx->dnames[n->dx->ndecls]=name;
        n->dx->dtypes[n->dx->ndecls]=dadt?ty_print(dadt):strdup(dty);   /* C2-f：ADT 打印取代串规范化 */
        /* 拆成独立语句：同一表达式里先写 n->dtypes 再把它作为 call 实参，
         * 在自举 stage1 上曾出现实参读到 NULL（ADT 丢失）；显式分步稳定。 */
        {
            Type *cadt=dadt;                /* 声明处按构造给出的语义类型（函数指针带签名）；空 = 给不出 */
            if(is_volatile&&cadt) cadt=type_apply_volatile(cadt);
            n->dx->dtypes_adt[n->dx->ndecls]=cadt;
        }
        ptype_push(n->dx->dnames[n->dx->ndecls],
                   n->dx->dtypes_adt?n->dx->dtypes_adt[n->dx->ndecls]:NULL);   /* 解析期可见（语义类型随名） */
        if(dalign){
            /* C11 _Alignas 局部对象：降对齐即报；局部 static 提升为全局后按对齐落址；
             * 非 static 局部依赖运行期栈重对齐——未实现，诚实拒绝（绝不静默忽略：
             * 被忽略的 _Alignas 会让对齐假设在运行期才崩）。 */
            int dln=cur()->line;
            (void)align_effective(name,dalign,ty_align_of(n->dx->dtypes_adt[n->dx->ndecls]),dln);   /* C3：语义对齐 */
            if(is_static){ alnd_add(n,n->dx->ndecls,dalign); algn_add(name); }
            else {
                cx_errorf("L%d: error: _Alignas(%d) on non-static local '%s' is not yet supported"
                        " (stack realignment; use a static or file-scope object)\n",
                        dln,dalign,n->dx->dnames[n->dx->ndecls]);
            }
        }
        n->dx->dinit [n->dx->ndecls]=init;
        n->dx->ndecls++;
    } while(accept(","));
    decl_fit(n);
    if(!SYM.DECL_KEEP_SEMI) expect(";");
    return n;
}
static int is_decl_start(void);
/* P3：VLA 声明走独立入口，parse_decl 保持 P2 原样（自举 stage1 对
 * parse_decl 帧/寄存器形状极敏感，原地加局部变量会触发误编译）。 */
static int is_vla_decl_ahead(void){
    if(!is_decl_start()) return 0;
    int q=LEX.IPOS;
    for(;;q++){
        Token*tq=tok_at(q);
        const char*s=tq->s;
        if(tq->kind==TK_EOF) break;
        if(!s||!strcmp(s,";")||!strcmp(s,"=")||!strcmp(s,",")
           ||!strcmp(s,")")||!strcmp(s,"{")) break;
        if(!strcmp(s,"[")&&tok_at(q+1)->s&&!strcmp(tok_at(q+1)->s,"[")){
            /* C23 属性 [[…]] 不是数组维度（2026-12-05）：扫到配对的 ]]，不计运行期维度——
               否则 `int x [[maybe_unused]];` 被当成 VLA，进 parse_vla_decl 后在 '[' 上炸 */
            int ad=0;
            for(;; q++){
                Token*tq2=tok_at(q);
                if(tq2->kind==TK_EOF) break;
                const char*t=tq2->s;
                if(t&&!strcmp(t,"[")) ad++;
                else if(t&&!strcmp(t,"]")){ ad--; if(ad==0) break; }
            }
            q++;
            continue;
        }
        if(!strcmp(s,"[")){
            /* 扫到配对的 ]：维度里出现标识符（sizeof 亦然）即运行期维度。
             * 2026-12-05：旧判定只看 `[` 后第一个 token 是否数字——`int v[2 * n]`
             * 被当成定长数组，随后在 parse_decl 里报 expect ']'（诚实但错拒）。 */
            int depth=0, runtime=0;
            for(q++;;q++){
                Token*tq2=tok_at(q);
                if(tq2->kind==TK_EOF) break;
                const char*t=tq2->s;           /* 数字/字符串 token 的 s 为 NULL */
                if(!t) continue;
                if(!strcmp(t,"[")||!strcmp(t,"(")) depth++;
                else if(!strcmp(t,"]")){ if(depth==0) break; depth--; }
                else if(!strcmp(t,")")) depth--;
                /* sizeof 是关键字（TK_KW）：定长路径只认整数字面量，仍归运行期维度 */
                else if(tq2->kind==TK_ID||(tq2->kind==TK_KW&&!strcmp(t,"sizeof"))) runtime=1;
            }
            if(runtime) return 1;
        }
    }
    return 0;
}
static Node* parse_vla_decl(void){
    Type *vadt=NULL;                    /* 说明符的语义类型（类型名之后的星号已并入） */
    char*base=parse_type_adt(&vadt,NULL,NULL,NULL);
    Node*n=nnew(N_DECL);
    /* 本入口固定只声明一个声明符（ndecls=1）：数组按 1 槽分配（2026-12-05 省堆；
       原按 64 槽，每条 VLA 声明多占 3.1K tryte）。 */
    n->dx->dnames=malloc(sizeof(char*));
    n->dx->dtypes=malloc(sizeof(char*));
    n->dx->dtypes_adt=malloc(sizeof(Type*));
    n->dx->dinit=calloc(1,sizeof(Node*));
    n->dx->dvla_dims=malloc(sizeof(Node**));
    n->dx->dvla_ndims=calloc(1,sizeof(int));
    char*name=take_name(cur()->line);
    Node**dims=NULL; int nd=0;
    while(at("[")){
        take();
        if(at("]")){ fprintf(stderr,"UNSUPPORTED: empty VLA dimension\n"); exit(2); }
        Node*d=parse_expr(); expect("]");
        if((d->k==N_NUM&&d->numw<=0)
           ||(d->k==N_UN&&d->e&&d->e->k==N_NUM&&d->numw<=0)){
            fprintf(stderr,"UNSUPPORTED: VLA dimension must be positive\n"); exit(2);
        }
        dims=realloc(dims,sizeof(Node*)*(size_t)(nd+1)); dims[nd++]=d;
    }
    char buf[256]; snprintf(buf,sizeof(buf),"%s*",base);
    n->dx->dnames[0]=name; n->dx->dtypes[0]=vadt?ty_print(vadt):strdup(buf);   /* C2-f：ADT 打印取代串规范化 */
    { Type*bt=vadt;                    /* 语义类型按构造给出（M2-3b C1-2）：每一维都是运行期维度 */
      for(int d=nd-1;d>=0&&bt;d--) bt=type_array(CX.types,bt,-1,1);
      n->dx->dtypes_adt[0]=bt; }
    n->dx->dvla_dims[0]=dims; n->dx->dvla_ndims[0]=nd; n->dx->ndecls=1;
    if(accept("=")){ fprintf(stderr,"UNSUPPORTED: VLA initializer\n"); exit(2); }
    expect(";");
    return n;
}
/* for(init;...) 的声明：分号属于 for 语法，声明本身不吃 */
static Node* parse_decl_nosemi(void){
    SYM.DECL_KEEP_SEMI=1; Node*n=parse_decl(); SYM.DECL_KEEP_SEMI=0;
    return n;
}
static int is_decl_start(void){
    Token*t=cur();
    if(t->kind==TK_ID && typedef_find(t->s)) return 1;   /* typedef 别名 */
    if(t->kind==TK_KW){
        /* 坑实录：类型清单共三处硬编码（is_kw / parse_type accept 链 /
           本表）——新类型三处都要补，漏一处即 parse_primary: bad 报错 */
        static const char*dt[]={"int","char","void","unsigned","signed","struct","union","va_list","const","extern","__tint2","__tint","__tbool",
            "static","inline","register","long","short","enum","__attribute__","volatile","_Complex","double","float",
            "typedef",                     /* 块作用域 typedef（2026-12-05） */
            "bool","_Bool",               /* C99 _Bool / C23 bool：此前 bool 是宏，走不到这里 */
            "typeof","typeof_unqual",       /* C11 / C23（2026-12-05）*/
            "__typeof","__typeof__",         /* GNU 拼写 */
            "_Noreturn","_Atomic",           /* C11 */
            "_Alignas",                    /* C11：_Alignas(N) 出现在声明说明符首位 */
            "constexpr",                   /* C23 */
            "auto",                        /* C23 类型推断 auto x = init; */
            "_Thread_local",               /* C11 */
            "_BitInt",                     /* C23 */
            NULL};
        for(int i=0;dt[i];i++) if(!strcmp(t->s,dt[i])){
            /* struct X; 与 struct X f() 区分：先看后面 */
            return 1;
        }
    }
    return 0;
}

static Node* parse_stmt(void){
    if(++SYM.PDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"statement nesting too deep (>%d)\n",AST_DEPTH_MAX); exit(1); }
    Node*n=parse_stmt_r(); SYM.PDEPTH--; return n;
}
/* 单语句体（if/else/while/do/for 的体）：C 法——声明不是语句，标签语句的
 * "后继语句"在块内是兄弟节点。两者出现在单语句位时此前被静默接受：
 *   if (c) int x;      → x 泄漏到外层块（tri-tcc 拒绝，本编译器编过）
 *   while (c) lab: x;  → 体=空标签，x 变无条件语句（静默错编）
 * 2026-12-05：诚实拒绝。 */
static Node* parse_body_stmt(void){
    int ln=cur()->line;
    Node*n=parse_stmt();
    if(n->k==N_DECL){
        cx_errorf("L%d: declaration is not a statement（声明须置于块中）\n",ln); }
    if(n->k==N_LABEL){
        cx_errorf("L%d: label is not allowed as a single-statement body（标签语句须置于块中）\n",ln); }
    return n;
}
static Node* parse_expr_r(void);
/* 逗号表达式（M2-3a B3）：expression = 赋值表达式 (',' 赋值表达式)*，左结合。节点用 N_BIN、算子
 * ","：左操作数求值后丢弃，值与类型取右操作数。表达式语句与 for 的 init / step 段照旧走 ->els 链。 */
static Node* parse_comma_expr(void){
    Node*n=parse_expr();
    while(at(",")){
        take(); Node*x=nnew(N_BIN); x->s=","; x->l=n; x->r=parse_expr(); n=x;
    }
    return n;
}
static Node* parse_expr(void){
    if(++SYM.EDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"expression nesting too deep (>%d)\n",AST_DEPTH_MAX); exit(1); }
    Node*n=parse_expr_r(); SYM.EDEPTH--; return n;
}
static Node* parse_stmt_r(void){  /* F8f 包装式：体在此，帽在包装 */
    /* C23 属性出现在语句首：[[maybe_unused]] int x; / [[fallthrough]]; */
    if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")) skip_attr();
    /* C11 _Static_assert（块作用域，2026-12-05）：不生成代码——消费并求值后返回空语句 */
    if(at("_Static_assert")){ int ln=cur()->line; take(); parse_static_assert(ln); return nnew(N_EXPR); }
    /* C 标签语句 name:（musl strlcpy 的 finish: 惯用法）——
       TK_ID + ":" 且非 case/default 形态 */
    if(atk(TK_ID)&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,":")
       &&strcmp(cur()->s,"case")&&strcmp(cur()->s,"default")){
        Node*n=nnew(N_LABEL); n->s=strdup(cur()->s);
        take(); take();                       /* name : */
        return n;
    }
    if(at("{")) return parse_block();
    if(accept("if")){
        expect("("); Node*n=nnew(N_IF); n->cond=parse_comma_expr(); expect(")");
        n->then=parse_body_stmt();
        if(accept("else")) n->els=parse_body_stmt();
        return n;
    }
    if(accept("while")){
        expect("("); Node*n=nnew(N_WHILE); n->cond=parse_comma_expr(); expect(")");
        n->stmt=parse_body_stmt(); return n;
    }
    if(accept("do")){
        /* do body while(cond); —— 用 N_FOR 表示：init=NULL cond=条件
           step=NULL，stmt=体。执行顺序：体 -> 判条件（do-while 语义）。
           gen 侧对 N_FOR 是 {init; while(cond){ stmt; step;} }，
           与 do-while 不符 —— 所以专门发 N_DOWHILE。 */
        Node*n=nnew(N_DOWHILE);
        n->stmt=parse_body_stmt();
        expect("while"); expect("("); n->cond=parse_comma_expr(); expect(")"); expect(";");
        return n;
    }
    if(accept("for")){
        expect("("); Node*n=nnew(N_FOR);
        if(!at(";")){
            if(is_decl_start()){
                n->init=parse_decl_nosemi();
            } else {
                n->init=parse_assign();
                Node*ci=n->init;
                while(accept(",")){ ci->els=parse_assign(); ci=ci->els; }
            }
        }
        expect(";");
        if(!at(";")) n->cond=parse_comma_expr();
        expect(";");
        if(!at(")")){
            /* step 段支持逗号列表 i++, r++（musl 双指针惯用法）：
               首个进 n->step，其余挂 n->els 链（gen FOR 分支逐个 eval）。 */
            n->step=parse_assign();
            Node*cur=n->step;
            while(accept(",")){
                Node*nx=parse_assign();
                cur->els=nx; cur=nx;
            }
        }
        expect(")"); n->stmt=parse_body_stmt(); return n;
    }
    if(accept("switch")){
        expect("("); Node*n=nnew(N_SWITCH); n->cond=parse_comma_expr(); expect(")");
        expect("{");
        /* 扁平收集：N_CASE/N_DEFAULT/普通语句（动态——自举源码 switch >64 项） */
        int scap=64;
        n->lx->items=malloc(sizeof(Node*)*scap);
        while(!at("}")&&!atk(TK_EOF)){
            if(accept("case")){
                /* case 常量表达式:（M2-3a B3：C11 6.8.1 constant-expression = 条件表达式，解析期 const_eval。
                 * 此前只收（可带负号的）字面量，其余报「must be an integer literal」） */
                int cln=cur()->line;
                tri_wide cv=0;
                if(!const_eval(parse_expr(),&cv))
                    cx_errorf("L%d: error: case label is not an integer constant expression\n",cln);
                expect(":");
                Node*c=nnew(N_CASE);
                c->numw=cv;      /* 45-trit 全精度，勿经 int 截断 */
                n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));
                n->lx->items[n->lx->nitems++]=c;
            } else if(accept("default")){
                expect(":");
                n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));
                n->lx->items[n->lx->nitems++]=nnew(N_DEFAULT);
            } else {
                n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));
                n->lx->items[n->lx->nitems++]=parse_stmt_rc();
            }
        }
        expect("}");
        return n;
    }
    if(accept("goto")){
        Node*n=nnew(N_GOTO); n->s=take_name(cur()->line); expect(";"); return n;
    }
    if(accept("return")){
        Node*n=nnew(N_RETURN);
        if(!at(";")) n->expr=parse_comma_expr();
        expect(";"); return n;
    }
    if(accept(";")) return nnew(N_BLOCK);   /* 空语句 ";"（for(...); 惯用法） */
    if(accept("break")){ expect(";"); return nnew(N_BREAK); }
    if(accept("continue")){ expect(";"); return nnew(N_CONT); }
    if(is_vla_decl_ahead()) return parse_vla_decl();
    if(is_decl_start()) return parse_decl();
    Node*n=nnew(N_EXPR); n->expr=parse_expr();
    /* 逗号表达式语句 n--, d[n]=s[n];：沿 els 链逐个求值 */
    {
        Node*cur=n->expr;
        while(accept(",")){ cur->els=parse_assign(); cur=cur->els; }
    }
    if(atk(TK_ID)&&n->expr->k==N_VAR&&!n->expr->els){
        /* `Q q = 1;` 而 Q 不是可见的类型名（典型：出了作用域的块内 typedef）——
         * 此前报 "expect ';' got 'q'"，指向错误的位置。C 里"标识符 标识符"不可能是
         * 表达式语句，所以这里一定是把未知类型名当了表达式。 */
        cx_errorf("L%d: error: unknown type name '%s' (not a typedef name visible here;\n"
                "  block-scope typedefs are not visible outside their block)\n",cur()->line,n->expr->s);
    }
    expect(";"); return n;
}

static Type *fn_ret_adt(const char *name);
static Type *fn_param_adt_now(const char *name,int i);
static Type *call_fn_type(Node *n);       /* B4-e：调用点签名（定义在语义类型助手区） */
static Type *call_param_adt(Node *n,int i);   /* B4-e：第 i 个形参语义类型（含间接调用签名） */
static const char *fn_ret_type_now(const char *name);
static int fsem_via_fnptr(const char *name);
static int type_is_complex_t(Type *t);
static int type_is_arith_scalar(Type *t);   /* B4-d：复合赋值两操作数的类型判据 */
static int type_is_float_t(Type *t){
    TypeKind k=t?type_kind(t):TY_INT;
    return k==TY_FLOAT||k==TY_DOUBLE||k==TY_LDOUBLE;
}
static const char *float_name_of(Type *t){
    TypeKind k=t?type_kind(t):TY_INT;
    return k==TY_FLOAT?"float":k==TY_LDOUBLE?"long double":"double";
}
/* tystr_is_float 已删（桥接清零批）：fsem 全部走语义类型（type_is_float_t）。 */
/* U3：纯结构判据——任何 .re/.im 成员访问都视为复数分量上下文。
 * is_cx_part 依赖 expr_type_adt(n->l) 的类型视图，某些降级路径（如全局 complex
 * 经 __real__ 初始化标量）视图会丢；整浮转换入口宁可漏放（留给 U4）也不能
 * 把"类型视图 double、载荷整数"的分量当 TF45 raw 走 FCVT。 */
static int is_cx_member_node(Node*n){
    return n && n->k==N_MEMBER && n->s && (!strcmp(n->s,"re")||!strcmp(n->s,"im"));
}
static int is_cx_part(Node *n){
    Type *bt;
    if(n->k!=N_MEMBER||!n->l||!n->s||(strcmp(n->s,"re")&&strcmp(n->s,"im"))) return 0;
    bt=expr_type_adt(n->l);
    return type_is_complex_t(n->arrow&&bt?type_base(bt):bt) || is_cx_member_node(n);
}
static Type*slot_adt(StructDef*sd,int mi);   /* 前置：匿名槽的语义类型（定义在初始化展开区） */
/* 诊断里的类型名：给了语义类型就打印它，其次取表达式的类型（M3-3b B3-a：入参由类型串换成 Type*，
 * 文本经打印唯一出口 ty_print——与原先直接打印类型串逐次相同，探针 5 S1/S10 共 1,242 次）。 */
static const char *fsem_tyname(Node *n, Type *tt, char *buf, int bsz){
    Type *t;
    if(tt){ char *s=ty_print(tt); snprintf(buf,bsz,"%s",s?s:"int"); free(s); return buf; }
    t=expr_type_adt(n);
    if(type_is_float_t(t)) return float_name_of(t);
    if(t){ char *s=type_to_string(t); snprintf(buf,bsz,"%s",s?s:"int"); free(s); return buf; } /* TRV-TY-EXEMPT: exprname-diag 表达式类型名诊断打印 C4 */
    return "int";
}
/* 整浮转换：from（表达式节点 fn 或语义类型 fty）→ to（节点 tn / 语义类型 tty）。 */
static void float_conv(int line, Node *fn, Type *fty, Node *tn, Type *tty){
    char a[40], b[40], msg[96];
    snprintf(msg,sizeof(msg),"%s -> %s",fsem_tyname(fn,fty,a,sizeof a),fsem_tyname(tn,tty,b,sizeof b));
    float_guard(line,"conversion",msg,-1,NULL);                   /* TRV-TEMP-FLOAT-GUARD */
}
static int expr_has_cx_part(Node*n);           /* U2/U3：复数分量子树判据，定义在下游类型层 */
/* U3：窄化整数类型——eval_cast 对这些目标先做 mod 取模再返回，无法直接承载 FCVT，
 * "转换+窄化"组合留 U4。fsem 放行判据与 gen_init_at/eval_store 发射判据共用此口径。 */
static int is_narrow_int_type(Type*t){
    if(!t) return 0;
    int k=type_kind(t);
    return k==TY_CHAR||k==TY_BOOL||k==TY_TBOOL||k==TY_TINT2||k==TY_BITINT;
}
/* U3：纯标量数值整浮转换能否放行。只有一侧浮点、另一侧是整数标量，且都不是
 * 指针/数组/结构/复数时才是 FCVT 能真实发射的形态（U3 放行面）；其余（指针↔浮点、
 * 聚合体、复数分量）仍走 float_conv 拒绝，留 U4。fn/fty 描述源，tn/tty 描述目标。 */
/* ---- F1-b：转换分类的唯一判据 ----
 * 返回 HirConv 的语义子集（与 cc/hir.h 的 H_CONV_* 对齐）：
 *   CONV_ILLEGAL 不能转换（指针 / 数组 / 聚合 / 复数 / 类型未知）
 *   CONV_NONE    表示相同（同浮点性、整数之间、指针之间）
 *   CONV_I2F     整数 → 浮点
 *   CONV_F2I     浮点 → 整数，向零截断
 *   CONV_TRUTH   标量 → _Bool / __tbool（真值）
 * 合法性判定与「要发什么转换」只在这里分叉；fsem 的放行、eval_cast 的发射都调它，
 * 别处不许再写一份 type_is_float_t 的比较来判整浮转换。 */
#define CONV_ILLEGAL (-1)
#define CONV_NONE    0
#define CONV_I2F     1
#define CONV_F2I     2
#define CONV_TRUTH   3
static int conv_classify(Type *from, Type *to){
    if(!from||!to) return CONV_ILLEGAL;
    int fk=type_kind(from), tk=type_kind(to);
    if(fk==TY_PTR||fk==TY_ARRAY||tk==TY_PTR||tk==TY_ARRAY) return CONV_ILLEGAL;
    if(fk==TY_STRUCT||fk==TY_UNION||tk==TY_STRUCT||tk==TY_UNION) return CONV_ILLEGAL;
    if(type_is_complex_t(from)||type_is_complex_t(to)) return CONV_ILLEGAL;
    if(tk==TY_BOOL||tk==TY_TBOOL) return CONV_TRUTH;
    int f=type_is_float_t(from), t=type_is_float_t(to);
    if(f==t) return CONV_NONE;
    return f?CONV_F2I:CONV_I2F;
}
static int float_conv_ok(Node *fn, Type *fty, Node *tn, Type *tty){
    Type *fs = fty ? fty : (fn?expr_type_adt(fn):NULL);
    Type *tt = tty ? tty : (tn?expr_type_adt(tn):NULL);
    int k=conv_classify(fs,tt);
    if(k!=CONV_I2F&&k!=CONV_F2I&&k!=CONV_TRUTH) return 0;   /* 同浮点性/非法一律不是整浮转换 */
    /* 旧口径：整数 → _Bool 不在这里放行（由 Bool 的专门判据管），只放行浮点 → _Bool */
    if(k==CONV_TRUTH && !type_is_float_t(fs)) return 0;
    /* 复数分量是「类型视图 double、载荷整数」，不属于整浮转换（U4-b 范围） */
    if((fn&&expr_has_cx_part(fn))||(tn&&expr_has_cx_part(tn))) return 0;
    return 1;
}
static void float_on(int line, const char *kind, const char *what, Type *t){
    char ex[48]; snprintf(ex,sizeof(ex)," on '%s'",float_name_of(t));
    float_guard(line,kind,what,-1,ex);                            /* TRV-TEMP-FLOAT-GUARD */
}
static int is_float_arith_op(const char*op);   /* U2：定义在下游类型层，fsem 先行引用 */
static int is_float_cmp_op(const char*op);     /* B4-a：关系比较算子，fsem 先行引用 */
/* B4-b：浮点真值/比较是否真实支持——opt=NULL 裸真值（单操作数浮点），
 * opt 非 NULL 关系比较（两侧至少一个浮点）。复数/指针/数组一律不支持。 */
static int float_truth_ok(const char*opt,Type*lt,Type*rt);
/* B4-e：&&/|| 的操作数只需是标量真值（C 6.5.14「each of the operands shall have
 * scalar type」）：浮点标量走 emit_ftruth（FEQ(a,+0.0)，-0.0 为假），整数 / 指针 /
 * 数组（求值为首地址）走 SLTU(x != 0)。复数载体（P5，结构体表示）与聚合体不在内。 */
static int truth_scalar_ok(Type *t){
    if(!t) return 1;                        /* 类型未知：按整数口径，行为与放行前一致 */
    if(type_is_complex_t(t)) return 0;
    int k=type_kind(t);
    return k!=TY_STRUCT&&k!=TY_UNION;
}
static int fsem(Node *n, int line);
/* 初始化式对目标语义类型 tadt 的整浮转换检查。标量：初始化表达式（或单元素花括号）；数组：逐元素
 * 按元素类型；结构体/联合体：花括号项数不超过成员数、成员全是标量时逐成员对照，其余（嵌套聚合、
 * 花括号省略）只走查表达式。M3-3b B3-a：数组 / 聚合体判定按 Type*（原类型串形参退役）。 */
static void fsem_init(Node *init, Type *tadt, int line){
    int tf=type_is_float_t(tadt), n, i, flat=1;
    StructDef *sd;
    if(!init||init->k==N_STR) return;
    if(init->k!=N_INITLIST){
        int ef=fsem(init,line);
        /* U3/B4-c：纯标量初始化整浮转换放行（如 int a=1.0）。ef 是 fsem 的
         * 放行协议值（浮点放行分支恒 0），不是类型——类型判据必须用
         * expr_type_adt：B4-c 放开 N_UN 一元负后 `double b=-a` 的 ef=0 而
         * init.adt=double，按 ef!=tf 会误判成 i2f（L2 double->double 实证）。 */
        Type*iat=expr_type_adt(init);
        int eft=iat?type_is_float_t(iat):(ef>0?1:0);
        if(ef>=0&&eft!=tf && !float_conv_ok(init,NULL,NULL,tadt))
            float_conv(line, init,NULL,NULL,tadt);
        return;
    }
    n=init->lx->nitems;
    if(tadt&&type_kind(tadt)==TY_ARRAY){
        for(i=0;i<n;i++) fsem_init(init->lx->items[i],type_base(tadt),line);
        return;
    }
    sd=struct_of(tadt);
    if(sd&&!strcmp(sd->name,"__trv_complex")){   /* P5：{1, 2} 以整数初值写 re/im 是既有用法，豁免 */
        for(i=0;i<n;i++) (void)fsem(init->lx->items[i],line);
        return;
    }
    if(sd){
        for(i=0;i<sd->nm;i++){
            Type *mat=slot_adt(sd,i);
            if(sd->m[i].anon||(mat&&type_kind(mat)==TY_ARRAY)||struct_of(mat)) flat=0;   /* C2-b */
        }
        if(flat&&n<=sd->nm){
            for(i=0;i<n;i++) fsem_init(init->lx->items[i],sd->m[i].adt,line);
            return;
        }
    } else if(n==1){
        fsem_init(init->lx->items[0],tadt,line);
        return;
    }
    for(i=0;i<n;i++) (void)fsem(init->lx->items[i],line);
}
static int fsem_call(Node *n, int line){
    int i;
    if(n->numw>0) line=(int)n->numw;
    if(n->e||fsem_via_fnptr(n->s)){      /* 经函数指针：签名能从调用点类型取到就按直接调用的同一判据检查 */
        Type *ft=call_fn_type(n);
        (void)fsem(n->e,line);
        for(i=0;i<n->cx->nargs;i++){
            Node *arg=n->cx->args[i];
            int af=fsem(arg,line);
            Type *pa=ft?call_param_adt(n,i):NULL;
            if(ft&&pa){
                /* B4-e：签名已知——标量整浮转换与直接调用同一条判据（代码生成
                 * eval_call 慢路径按同一入口转换）。 */
                if(af>=0&&af!=type_is_float_t(pa)
                   && !(type_kind(pa)==TY_BOOL&&!expr_has_cx_part(arg))
                   && !float_conv_ok(arg,NULL,NULL,pa))
                    float_conv(line,arg,NULL,NULL,pa);
            } else if(!ft&&af>0){
                /* 签名缺失：保留 ABI 守卫（C 要求原型一致，无法判定形参载体）。 */
                float_guard(line,"argument","indirect call",-1," (function-pointer signatures are not modelled)");   /* TRV-TEMP-FLOAT-GUARD */
            }
            /* ft 已知但 pa=NULL：变参多出的实参，按 9-tryte 载体传递（与直接调用同口径） */
        }
        return ft?type_is_float_t(type_ret(ft)):0;
    }
    for(i=0;i<n->cx->nargs;i++){
        Node *arg=n->cx->args[i];
        int af=fsem(arg,line);
        Type *pa=call_param_adt(n,i);
        /* DEF-F2BOOL-CAST-01：浮点实参 → _Bool 形参是可行真值转换（emit_ftruth），
         * 不属被拦截的数值整浮转换；复数分量仍拒。
         * B4-e：标量整浮实参转换放行（eval_call 慢路径发射 FCVT）。 */
        if(pa&&af>=0&&af!=type_is_float_t(pa)
           && !(type_kind(pa)==TY_BOOL&&!expr_has_cx_part(arg))
           && !float_conv_ok(arg,NULL,NULL,pa))
            float_conv(line,arg,NULL,NULL,pa);
    }
    { Type *ra=fn_ret_adt(n->s); return ra?type_is_float_t(ra):0; }
}
/* 表达式的浮点性：1 = 浮点值，0 = 非浮点，-1 = P5 复数分量（豁免）。line 是所在语句的首行；
 * 赋值与调用自带源行（n->numw）、自增自带 n->slen，诊断尽量指向准确的那一行。 */
static int fsem(Node *n, int line){
    Type *lt,*rt; int f,g,k; const char *op;
    if(!n) return 0;
    switch(n->k){
    case N_NUM: return (n->s&&!strcmp(n->s,TRV_FLT_MARK))?1:0;    /* U1-1：浮点字面量返回浮点性；整型返回 0 */
    case N_STR: case N_SIZEOF: case N_ERR: return 0;    /* sizeof 的操作数不求值；毒化表达式不报 */
    case N_VAR: return type_is_float_t(expr_type_adt(n));
    case N_INDEX:
        if(fsem(n->r,line)>0) float_on(line,"truth","array subscript",expr_type_adt(n->r));
        (void)fsem(n->l,line);
        return type_is_float_t(expr_type_adt(n));
    case N_MEMBER:
        f=is_cx_part(n); (void)fsem(n->l,line);
        return f?-1:type_is_float_t(expr_type_adt(n));
    case N_DEREF: (void)fsem(n->e,line); return type_is_float_t(expr_type_adt(n));
    case N_ADDR: (void)fsem(n->e,line); return 0;
    case N_UN:
        f=fsem(n->e,line);
        /* B4-c: `!`（emit_ftruth FEQ）与一元负 `-`（emit_fneg_raw 符号 trit
         * 翻转）按已接通能力放行；复数分量（视图 double、载荷整数）仍拒；
         * `~` 对浮点是 C 约束违规，永久拒。 */
        int float_neg_ok = !strcmp(n->s,"-") && !expr_has_cx_part(n)
            && float_truth_ok(NULL,expr_type_adt(n->e),NULL);
        if(f>0 && !((!strcmp(n->s,"!")||!strcmp(n->s,"-")) && !expr_has_cx_part(n)
                    && float_truth_ok(NULL,expr_type_adt(n->e),NULL))
                && !float_neg_ok)
            float_on(line, !strcmp(n->s,"-")?"negation":!strcmp(n->s,"!")?"truth":"operation", n->s,
                     expr_type_adt(n->e));
        /* B4-e（DEF-FNEG-CONTEXT-01）：一元负的结果仍是浮点值（C 6.5.3.3；expr_type_calc
         * 自 B4-c 起已按此标注）。此前恒返回 0，外层赋值/二元操作数/return 把 -a 当整数，
         * `x=-a` 误报 double -> double、`b+(-a)` 误报 arithmetic。float_neg_ok 已含
         * 「操作数是浮点标量且非复数分量」三条判据；`!` 与 `~` 仍返回 0。 */
        return float_neg_ok;
    case N_BIN:
        if(!strcmp(n->s,",")) return fsem(n->r,line);   /* 逗号表达式：浮点性只看右操作数（左操作数的值丢弃） */
        f=fsem(n->l,line); g=fsem(n->r,line);
        if(!(f>0||g>0)) return 0;
        lt=expr_type_adt(n->l); rt=expr_type_adt(n->r);
        k=type_kind(lt); if((k==TY_PTR||k==TY_ARRAY)&&g<=0) return 0;      /* 指针 ± 整数 */
        k=type_kind(rt); if((k==TY_PTR||k==TY_ARRAY)&&f<=0) return 0;
        op=n->s;
        /* U2 放行判据：同类型浮点四则已由 B3 F 后端真实发射，不再一律 float_on。
         * 比较 / 真值 / 混合类型 / 一元负 / 整浮转换仍拦（U3/U4）。这个布尔量是
         * N_BIN 块内唯一放行开关，红锁靠它定位契约是否被无声回退。 */
        int float_arith_ok = (f>0 && g>0 && lt && rt
                              && type_is_float_t(lt) && type_is_float_t(rt)
                              && is_float_arith_op(op));
        /* U3 混合算术放行：一侧浮点、另一侧整数标量，op ∈ 四则；结果按浮点计。
         * 比较 / 真值（< > == != && ||）不放行，仍走下方 float_on（U4）。 */
        int mixed_arith_ok = (lt && rt && is_float_arith_op(op)
                              && ((type_is_float_t(lt)&&!type_is_float_t(rt)
                                   && type_kind(rt)!=TY_PTR&&type_kind(rt)!=TY_ARRAY)
                               || (type_is_float_t(rt)&&!type_is_float_t(lt)
                                   && type_kind(lt)!=TY_PTR&&type_kind(lt)!=TY_ARRAY)));
        if(float_arith_ok || mixed_arith_ok) return 1;   /* 结果仍是浮点值 */
        /* B4-a: 比较放行判据：关系比较由 eval_bin 的 emit_fcmp_v 真实发射，
         * 结果落整数域（0/1）——返回 0 而非 1。复数分量、指针 mix、非比较
         * 形态仍走下方 float_on 拒绝。 */
        int float_cmp_ok = is_float_cmp_op(op) && !expr_has_cx_part(n)
            && (f>0||g>0) && lt && rt
            && !type_is_complex_t(lt) && !type_is_complex_t(rt)
            && type_kind(lt)!=TY_PTR && type_kind(lt)!=TY_ARRAY
            && type_kind(rt)!=TY_PTR && type_kind(rt)!=TY_ARRAY
            && (type_is_float_t(lt)||type_is_float_t(rt));
        if(float_cmp_ok) return 0;                       /* 比较结果是整数 */
        /* B4-c: 真值放行——&&/|| 两侧浮点由 emit_ftruth 的 FEQ(a,+0.0) 短路实现，
         * 结果落整数域（0/1）——返回 0。-0.0 已可构造且语义正确。
         * B4-e：不再要求两侧都是浮点——每侧只需是标量真值（浮点侧 FEQ、整数/指针侧
         * SLTU，eval_bin 按每侧类型分派）；复数载体与聚合体仍拒。 */
        int float_logic_ok = (!strcmp(op,"&&")||!strcmp(op,"||"))
            && !expr_has_cx_part(n) && (f>0||g>0)
            && truth_scalar_ok(expr_type_adt(n->l))
            && truth_scalar_ok(expr_type_adt(n->r));
        if(float_logic_ok) return 0;
        float_on(line, (!strcmp(op,"&&")||!strcmp(op,"||"))?"truth"
                     : (op[0]=='<'||op[0]=='>'||!strcmp(op,"==")||!strcmp(op,"!="))?"comparison":"arithmetic",
                     op, expr_type_adt(f>0?n->l:n->r));
        return 0;
    case N_ASSIGN:
        if(n->numw>0) line=(int)n->numw;
        if(n->r&&n->r->k==N_BIN&&n->r->l==n->l){    /* 复合赋值 a op= b：解析成 a = a op b，左操作数共用同一节点 */
            f=fsem(n->l,line); g=fsem(n->r->r,line);
            if(f>0||g>0){
                lt=expr_type_adt(n->l); k=type_kind(lt);
                if(!((k==TY_PTR||k==TY_ARRAY)&&g<=0)){
                    /* B4-d: += -= *= /= 浮点已由解析层展开 a=a op b + eval_bin 的
                     * F 算术（B4-a）+ eval_store 通用路径真实实现，放行；
                     * %= 对浮点是 C 约束违规，永久拒。
                     * 放行还要求两操作数都是算术标量（C 6.5.16.2）：指针 / 数组 / 聚合体
                     * 作某一侧配浮点（p += 1.0、a += p、s /= 2.0）是约束违规，只按运算符
                     * 放行会让它们编译通过并静默算错（XPASS 扫掠实测 10 个形态）。 */
                    int b4d_ok = (!strcmp(n->r->s,"+")||!strcmp(n->r->s,"-")
                                  ||!strcmp(n->r->s,"*")||!strcmp(n->r->s,"/"))
                        && !expr_has_cx_part(n)
                        && type_is_arith_scalar(lt)
                        && type_is_arith_scalar(expr_type_adt(n->r->r));
                    if(!b4d_ok){
                        char opb[8]; snprintf(opb,sizeof(opb),"%s=",n->r->s);
                        float_on(line,"arithmetic",opb,expr_type_adt(f>0?n->l:n->r->r));
                    }
                }
            }
            return f<0?g:f;
        }
        f=fsem(n->l,line); g=fsem(n->r,line);
        /* U3：纯标量赋值整浮转换放行（走 FCVT）；复合/聚合/指针仍拒绝 */
        /* B4-0 bug A：目标节点由 f（左=目标）选反了——f=0 时 from/to 都选中 n->r（浮点），
         * 误报 "double -> double"。目标节点应按 g（右=源）反选：f?n->r:n->l，与 N_IF
         * 5277 行 f?n->then:n->els / f?n->els:n->then 的互补写法一致。 */
        if(f>=0&&g>=0&&f!=g
           && !float_conv_ok(g?n->r:n->l, NULL, f?n->r:n->l, NULL))
            float_conv(line, g?n->r:n->l, NULL, f?n->r:n->l, NULL);
        return f<0?g:f;
    case N_PREINC: case N_POSTINC:
        if(n->slen>0) line=n->slen;
        /* B4-d: 浮点标量 ++/-- 由 emit_fincdec（FADD/FSUB ±1.0，B4-d 新发射器）
         * 真实实现，放行；复数分量（视图 double、载荷整数）仍拒。 */
        if(fsem(n->e,line)>0
           && !(type_is_float_t(expr_type_adt(n->e)) && !expr_has_cx_part(n->e)))
            float_on(line,"arithmetic",n->numw>0?"++":"--",expr_type_adt(n->e));
        /* 结果仍是浮点值：外层表达式（b=a++、a++ 参与算术、return x++）据此判类型。
         * 此前一律返回 0，a++ 作操作数时外层按「一侧整数」错拒（floating-point arithmetic '+'）。 */
        return (n->e&&type_is_float_t(expr_type_adt(n->e))&&!expr_has_cx_part(n->e))?1:0;
    case N_IF:                                             /* 表达式位置的三目 */
        /* B4-c: 真值放行——三目 cond 是浮点标量时由 gen_brfalse 的
         * emit_ftruth（FEQ(a,+0.0)）实现，不再拦截。 */
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","?:",expr_type_adt(n->cond));
        f=fsem(n->then,line); g=fsem(n->els,line);
        /* B4-e：两臂整浮性不同时按标量转换放行（C 6.5.15 常用算术转换），
         * eval 的 N_IF 在选中臂落槽后发射 FCVT；指针 / 复数 / 聚合体仍拒。 */
        if(f>=0&&g>=0&&f!=g
           && !float_conv_ok(f?n->then:n->els,NULL,f?n->els:n->then,NULL))
            float_conv(line, f?n->then:n->els, NULL, f?n->els:n->then, NULL);
        return f<0?g:f;
    case N_CAST:
        f=fsem(n->e,line); g=(n->cx&&n->cx->fty)?type_is_float_t(n->cx->fty):0;   /* 目标语义类型在 cx->fty（桥接清零批） */
        /* U3：纯标量数值转换放行（走 FCVT），指针/复数/聚合体仍拒绝；(void) 是丢弃 */
        if(f>=0&&f!=g&&strcmp(n->s,"void")
           && !float_conv_ok(n->e,NULL,NULL,n->cx?n->cx->fty:NULL))
            float_conv(line, n->e,NULL,NULL,n->cx?n->cx->fty:NULL);
        return g;
    case N_CALL: return fsem_call(n,line);
    case N_VAARG: (void)fsem(n->e,line); return (n->cx&&n->cx->fty)?type_is_float_t(n->cx->fty):0;
    case N_COMPOUND:
        fsem_init(n->e, n->cx?n->cx->fty:NULL, line);
        return (n->cx&&n->cx->fty)?type_is_float_t(n->cx->fty):0;
    case N_INITLIST:
        for(k=0;k<n->lx->nitems;k++) (void)fsem(n->lx->items[k],line);
        return 0;
    default: return 0;
    }
}
/* 逗号列表（表达式语句、for 的 init/step 段）：逐项走查，返回最后一项的浮点性。
 * 三目的 els 是第三臂，不是列表。 */
static int fsem_chain(Node *e,int line){
    int f=0;
    for(; e; e=(e->k==N_IF)?NULL:e->els) f=fsem(e,line);
    return f;
}
/* 一条语句（不含嵌套块——块由它自己的 parse_block 循环逐条检查）。 */
static void fsem_stmt(Node *n, int line){
    int i;
    if(!n||n->k==N_BLOCK) return;
    switch(n->k){
    case N_DECL:
        for(i=0;i<n->dx->ndecls;i++) fsem_init(n->dx->dinit[i],
                            n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL, line);
        break;
    case N_EXPR: fsem_chain(n->expr,line); break;
    case N_RETURN:
        if(n->expr){
            i=fsem(n->expr,line);
            /* DEF-F2BOOL-CAST-01：浮点表达式 return 给 _Bool 函数是真值转换，放行 */
            if(SYM.CUR_FN_RET_ADT&&i>=0&&i!=type_is_float_t(SYM.CUR_FN_RET_ADT)
               && !(type_kind(SYM.CUR_FN_RET_ADT)==TY_BOOL&&!expr_has_cx_part(n->expr))
               && !float_conv_ok(n->expr,NULL,NULL,SYM.CUR_FN_RET_ADT))   /* B4-e：标量整浮转换放行（N_RETURN 接 FCVT） */
                float_conv(line, n->expr,NULL,NULL,SYM.CUR_FN_RET_ADT);
        }
        break;
    case N_IF:
        /* B4-c: 语句级真值放行——if/while/for/do 的浮点标量 cond 由
         * gen_brfalse/gen_brtrue 的 FEQ(a,+0.0) / 复用 F 比较实现；
         * switch（浮点控制表达式）C 约束违规仍拒（永久豁免）。 */
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","if",expr_type_adt(n->cond));
        fsem_stmt(n->then,line); fsem_stmt(n->els,line); break;
    case N_WHILE:
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","while",expr_type_adt(n->cond));
        fsem_stmt(n->stmt,line); break;
    case N_DOWHILE:
        fsem_stmt(n->stmt,line);
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","do-while",expr_type_adt(n->cond));
        break;
    case N_FOR:
        if(n->init){ if(n->init->k==N_DECL) fsem_stmt(n->init,line); else fsem_chain(n->init,line); }
        if(n->cond&&fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","for",expr_type_adt(n->cond));
        if(n->step) fsem_chain(n->step,line);
        fsem_stmt(n->stmt,line); break;
    case N_SWITCH:
        if(fsem(n->cond,line)>0) float_on(line,"truth","switch",expr_type_adt(n->cond));
        for(i=0;i<n->lx->nitems;i++) fsem_stmt(n->lx->items[i],line);   /* 体内语句平铺，与外层同作用域 */
        break;
    default: break;
    }
}
/* S4：语句级恢复。本条语句期间出过错（含词法层已报错、这里才被毒化的）→ 丢弃本条（毒化节点的唯一
 * 出口）；没在 ; 或本条自己的 } 上自然收尾、或一个记号都没吃，才同步到本条的 ; 或 }——花括号从语句
 * 起点数配平（`int v[3] = {[9] = 1};` 的初始化列表括号在此之前已吃掉，从出错处起数会把它当成块尾）。
 * 进入前就带着错的（外层构造的头出了错）原样带出去：由外层语句循环丢弃外层整条。不用 setjmp。 */
static Node* parse_stmt_rc(void){
    int p0=LEX.IPOS, e0=CX.err_cnt, b0=CX.err_bad, d=0, i;
    Node*n=parse_stmt();
    if(CX.err_cnt!=e0||CX.err_bad!=b0||p0==LEX.IPOS){
        Token*pv=LEX.IPOS>p0?tok_at(LEX.IPOS-1):NULL;
        for(i=p0;i<LEX.IPOS;i++){ Token*t=tok_at(i); if(t->s&&!strcmp(t->s,"{")) d++; else if(t->s&&!strcmp(t->s,"}")) d--; }
        if(p0==LEX.IPOS||d>0||!(pv->s&&(!strcmp(pv->s,";")||!strcmp(pv->s,"}")))){
            while(!atk(TK_EOF)){                 /* 同步：到本条的 ; 或本条最后一个 } 为止，块的 } 留给块循环 */
                if(at("{")) d++;
                else if(at("}")){
                    if(d<=0) break;
                    LEX.IPOS++;
                    d--;
                    if(!d) break;
                    continue;
                }
                else if(at(";")&&!d){
                    LEX.IPOS++;
                    break;
                }
                LEX.IPOS++;
            }
        }
        n=nnew(N_EXPR);
    }
    CX.err_bad=b0;
    return n;
}
static Node* parse_block(void){
    expect("{"); Node*n=nnew(N_BLOCK); int cap=0;
    sym_open();                                    /* 解析期作用域：块内声明出块即不可见（B7：统一表本层基线） */
    while(!at("}")&&!atk(TK_EOF)){
        int ln=cur()->line;
        int e0=CX.err_cnt;
        n->lx->items=grow(n->lx->items,&cap,n->lx->nitems,sizeof(Node*));
        n->lx->items[n->lx->nitems++]=parse_stmt_rc();
        if(LEX.FLOAT_SEEN&&CX.err_cnt==e0) fsem_stmt(n->lx->items[n->lx->nitems-1],ln);   /* TRV-TEMP-FLOAT-GUARD：语句解析完即查；出过错的语句已丢弃，不走查 */
        tok_release();                             /* 1b-1-release：本语句已消费的段可回收 */
    }
    sym_close();
    expect("}"); return n;
}

/* 动态表扩容：n 为即将写入的下标 */
#define GROW(arr, cap, n, type) do{                                 \
        if((n)>=(cap)){                                             \
            (cap)=(cap)?(cap):8;                                    \
            while((n)>=(cap))(cap)*=2;                              \
            (arr)=realloc((arr),(size_t)(cap)*sizeof(type));        \
            if(!(arr)){ fprintf(stderr,"oom\n"); exit(1); }         \
        }                                                           \
    }while(0)


/* 布局表整数键（M3-3b B1）：聚合体的规范类型串 "struct <uname>" / "union <uname>" 进驻留池，
 * 返回池里那份的指针。标签名长度不设上限（按实际长度分配）；每条聚合体登记一次。 */
static const char* struct_key(int is_union,const char*name){
    size_t cap;
    char*kb;
    const char*k;
    cap=strlen(name?name:"")+8;        /* 最长前缀 "union " 6 字 + 结尾 NUL */
    kb=malloc(cap);
    if(!kb){ fprintf(stderr,"trirv_cc: out of memory（布局表键）\n"); exit(125); }
    snprintf(kb,cap,"%s%s",is_union?"union ":"struct ",name?name:"");
    k=str_intern(kb,(int)strlen(kb));
    free(kb);
    return k;
}
/* 布局表查找——整数键（M3-3b B1）。键 = 规范类型串在驻留池里的指针（StructDef.ikey）：
 * 类型串 → 池内指针 → 逐条比指针；不解析类型串前缀，也不拿类型串做比较。struct X 与
 * union X 是不同的类型（共用标签命名空间：见 tag_declare）——前缀是键的一部分，两份键不同。
 * 查不到 = 这个串不是任何已定义聚合体的规范类型串（标量/指针/数组/别名名/未定义标签）。
 * 手里只有类型串的调用点走这里；拿到 Type* 的走 struct_of（按指针恒等反查）。 */
static StructDef* struct_find(const char*ty){
    const char*k;
    int i;
    if(!ty) return NULL;
    k=str_pool_find(ty,(int)strlen(ty));
    if(!k) return NULL;
    for(i=0;i<SYM.NSTRUCT;i++)
        if(SYM.STRUCTS[i].ikey==k) return &SYM.STRUCTS[i];
    return NULL;
}
/* Type* → 布局表（C2-a）：按聚合体定义（TypeStruct）恒等反查（线性扫表，自编译 31 条，非热点）。
 * 哨兵（__trv_complex 手工登记）与导入不透明聚合体 adt=NULL，查不到 = 与旧串路径同判。
 * 不在 TY_HELPER_NAMES 闭集：吃 Type* 不吃类型串，不是字符串类型助手。
 * DEF-QUAL-AGG-01（2026-12-09，B2-a 引入）：此前按 Type 指针恒等。限定形态（type_qualified）是
 * **共享 sdef 的浅拷贝**——`volatile struct P` 成员 / 变量的语义类型与布局表里那份不是同一个
 * 指针，按指针查落空，括号初始化被当成标量只填第一个成员（成员 / 局部 / 全局三种位置都错）。 */
static StructDef* struct_of(Type *t){
    int i, k;
    TypeStruct *ts;
    if(!t) return NULL;
    k=type_kind(t);
    if(k!=TY_STRUCT&&k!=TY_UNION) return NULL;
    ts=type_struct_info(t);
    for(i=0;i<SYM.NSTRUCT;i++){
        Type *a=SYM.STRUCTS[i].adt;
        if(a&&(a==t||(ts&&type_struct_info(a)==ts))) return &SYM.STRUCTS[i];
    }
    return NULL;
}

/* C2-d：char 系（plain/unsigned/signed char）判定的语义版——吃 Type* 不吃串，不入闭集 */
static int is_char_t(Type *t){
    if(!t) return 0;
    int k=type_kind(t);
    return k==TY_CHAR||k==TY_UCHAR||k==TY_SCHAR;
}
/* 不完整聚合体诊断（C11 6.7p7 / 6.5.3.4p1 / 6.7.2.1p3；2026-12-05）：`struct S;` 前向声明
 * 此前被拒，所以"从未定义的 struct 当完整类型用"进不来；现在前向声明可用，这一路必须
 * 有诊断——否则 ty_bytes 取不到布局按 0 处理（sizeof 得 9、对象不占空间）静默错编。
 * M3-3b B3-a：按语义类型判（原按类型串剥维度后查布局表；两者在 18,353 次现场上一致，探针 5）——
 * 数组看元素类型；元素是没进布局表的聚合体 = 不完整；指针 / 其他类型 / 语义缺席 = 完整。
 * 返回 NULL = 类型完整（或不是聚合体）；否则返回那个不完整聚合体的语义类型（诊断里打印用）。 */
static Type* incomplete_agg(Type *adt){
    if(!adt) return NULL;
    while(type_kind(adt)==TY_ARRAY) adt=type_base(adt);
    if(type_kind(adt)!=TY_STRUCT&&type_kind(adt)!=TY_UNION) return NULL;
    return struct_of(adt)?NULL:adt;
}
/* P5：_Complex 的 pair ABI 复用结构体布局：re@0、im@9、size 18、align 9。 */
static void complex_struct_init(void){
    { int ci; for(ci=0;ci<SYM.NSTRUCT;ci++)   /* C2-a：幂等探针改按名扫布局表（哨兵不进 Type ADT，struct_of 不可用） */
        if(!strcmp(SYM.STRUCTS[ci].name,"__trv_complex")) return; }
    StructDef sd={0};
    sd.name=strdup("__trv_complex");
    sd.ikey=struct_key(0,"__trv_complex");   /* M3-3b B1：哨兵同样挂整数键（struct_type_cb("struct __trv_complex") 按键查） */
    sd.m=malloc(sizeof(Member)*2);
    sd.m[0].name=strdup("re"); sd.m[0].ty=strdup("double"); sd.m[0].off=0;
    sd.m[1].name=strdup("im"); sd.m[1].ty=strdup("double"); sd.m[1].off=9;
    sd.m[0].adt=type_basic(CX.types,TY_DOUBLE);
    sd.m[1].adt=type_basic(CX.types,TY_DOUBLE);
    sd.nm=2; sd.cap=2; sd.size=18; sd.aln=9;
    GROW(SYM.STRUCTS,SYM.CAPSTRUCT,SYM.NSTRUCT,StructDef);
    SYM.STRUCTS[SYM.NSTRUCT++]=sd;
}

static Type *struct_type_cb(const char *ty){
    StructDef *sd;
    if(!CX.types) return NULL;
    sd=struct_find(ty);
    if(!sd) return NULL;
    return struct_type_of(sd);
}
/* 聚合体的 Type ADT 类型：按 StructDef 在表里的下标缓存，第一次取时把成员登记进去。结构体定义收尾时
 * 也调它（C1-2）：类型全程按构造传之后，不再有「生成期按类型串查一次」顺带补成员的那一步——
 * typedef struct Node Node; 写在 struct Node 的定义之前时，别名的语义类型是定义前建的那份不完整
 * 类型，没人补就一直没有成员（e->k 报 unknown member）。按标签名进驻池的不完整类型只有一份，
 * 这里补全的就是那份。 */
static Type *struct_type_of(StructDef *sd){
    Type *t;
    TypeField *fs;

    int idx, i, ok = 1;
    if(!CX.types) return NULL;
    idx=(int)(sd-SYM.STRUCTS);
    if(idx<0 || idx>=SYM.NSTRUCT) return NULL;
    if(idx>=SYM.TYPE_STRUCT_CAP){
        int old=SYM.TYPE_STRUCT_CAP;
        Type **n=realloc(SYM.TYPE_STRUCT_CACHE,(size_t)(idx+1)*sizeof(Type*));
        if(!n) return NULL;
        memset(n+old,0,(size_t)(idx+1-old)*sizeof(Type*));
        SYM.TYPE_STRUCT_CACHE=n;
        SYM.TYPE_STRUCT_CAP=idx+1;
    }
    if(!SYM.TYPE_STRUCT_CACHE) return NULL;
    if(SYM.TYPE_STRUCT_CACHE[idx]) return SYM.TYPE_STRUCT_CACHE[idx];
    t=type_struct_incomplete(CX.types,sd->name,sd->is_union);
    if(!t) return NULL;
    SYM.TYPE_STRUCT_CACHE[idx]=t;
    sd->adt=t;    /* C2-a：反向挂点（struct_of 反查）；缓存命中路径同一份 sd，不再重设 */
    fs=calloc((size_t)(sd->nm?sd->nm:1),sizeof(TypeField));
    if(!fs) return NULL;
    for(i=0;i<sd->nm;i++){
        fs[i].name=sd->m[i].name;
        fs[i].type=sd->m[i].adt;                    /* 登记时按构造给出（M2-3b C1-2）；为空只可能是说明符给不出类型 */
        fs[i].bit_pos=0;
        fs[i].bit_size=0;
        if(!fs[i].type){ ok=0; break; }
    }
    if(ok) type_struct_complete(CX.types,t,fs,sd->nm);
    free(fs);
    if(ok && sd->layout_fix){
        /* 布局真值 = StructDef。两份布局此前恒一致（成员都落在 9 的倍数、互不重叠），
           两种新形态首次让它们分叉：① _Alignas 成员的槽对齐 lcm(9,N) 不是 ADT
           layout_struct 的默认 9 规则能推出的（addr_of 取 ADT 偏移，`&s.x - &s`
           曾算出 9 而非 72）；② 匿名 struct/union 成员被注入外层后彼此重叠，
           ADT 的顺序布局会把它们排开（sizeof(struct V) 曾算成 45 而非 36）。
           仅 layout_fix 聚合体才校正，其余聚合体的 ADT 值保持原样（既有行为不变）。 */
        TypeStruct *ts=type_struct_info(t);
        if(ts){
            for(i=0;i<sd->nm;i++)
                if(i<ts->nfields) ts->fields[i].offset=(unsigned)sd->m[i].off;
            t->align=(unsigned)(sd->aln>0?sd->aln:9);
            t->size=(unsigned)sd->size;
        }
    }
    return ok?t:NULL;
}

/* 类型自然对齐（tryte；C11 6.7.5 "不得削弱对齐" 的判定基准，与 tri-tcc 同口径）：
 * char 系/__tbool=1，__tint2=4，数组取元素，struct/union 取 aln，其余标量与指针 9。 */
static int natural_gcd(int a,int b){ int g=a>0?a:1, h=b; while(h){ int r=g%h; g=h; h=r; } return g; }
static int natural_lcm(int a,int b){ return a/natural_gcd(a,b)*b; }
/* _Alignas 的生效对齐：align < 自然对齐 → 诚实拒绝（C11/C23 6.7.5 约束）；
 * 否则 lcm(自然, align)——TriRV 的 9-tryte 槽不是 2 的幂，只能取最小公倍数
 * 同时满足两者（与 tri-tcc 的 tri_lcm(base,a) 同规则，两列布局一致）。 */
static int align_effective(const char*name,int align,int natural,int line){
    if(align&&align<natural){
        cx_errorf("L%d: error: '_Alignas' specifiers cannot reduce alignment of '%s'"
                        " (requested %d, natural %d)\n",line,name?name:"?",align,natural);
    }
    if(align&&align>natural) return natural_lcm(natural,align);
    return natural;
}

/* C23 _BitInt(N) 说明符（2026-12-05）：解析 "(常量表达式)" 并做约束检查，返回宽度 N。
 * 宽度上限 64——与 tri-tcc 第二列同口径（>64 的 _BitInt/_BinBig 出主线，ADR-43）。
 * 类型由 type_bitint 按宽度构造，类型串（"_BitInt(N)" / "unsigned _BitInt(N)"）由它打印。 */
static int bitint_spec(int uns){
    int ln=cur()->line;
    expect("(");
    Node*e=parse_expr(); tri_wide v=0;
    if(!const_eval(e,&v)){
        cx_errorf("L%d: error: '_BitInt' argument is not an integer constant expression\n",ln);
    }
    expect(")");
    if(v<=0){
        cx_errorf("L%d: error: '_BitInt' argument '%lld' is not a positive integer constant expression\n",
                ln,(long long)v); v=8;
    }
    if(!uns&&v<2){
        cx_errorf("L%d: error: 'signed _BitInt' argument must be at least 2\n",ln); v=2;
    }
    if(v>64){
        cx_errorf("L%d: error: bit-precise integer type '_BitInt(%lld)' is not supported:"
                " the maximum width is 64 (trirv_cc; _BitInt(N>64) is out of mainline per ADR-43)\n",
                ln,(long long)v); v=64;
    }
    return (int)v;
}
/* C11 _Alignof(T) / alignof(T)（2026-12-05）：类型名 → 对齐（tryte）。
 * 规则 = Type ADT 的 align（与 layout_struct / ty_bytes 同源）：
 * char、__tbool 为 1；__tint2 为 4；struct/union/数组取成员/元素最大对齐
 * （layout_struct 默认 9）；其余标量与指针 9。
 * 在解析期折叠为 N_NUM——类型此时已完整登记（C 作用域规则），不新增节点种类。 */
static int ty_align_of(Type *adt){
    if(!adt) return 9;   /* 毒化兜底；原串回退分支（is_char_ty/is_bool_ty/__tint2/__tbool 的 strcmp）随语义化退役 */
    {   /* 已登记的聚合体以布局真值为准（_Alignas 成员抬高了 aln 时 ADT 不知道）；
         * 数组对齐 = 元素对齐 */
        StructDef*sd=struct_of(adt);   /* C2-a：语义类型反查（adt 空只可能是毒化语句，到不了这） */
        if(sd&&sd->aln>0) return sd->aln;
        if(type_kind(adt)==TY_ARRAY){ int a=ty_align_of(type_base(adt)); return a>0?a:9; }   /* C2-f：语义递归 */
    }
    if(type_align(adt)>0) return (int)type_align(adt);
    return 9;
}
/* C11 _Alignas 实参（2026-12-05）：_Alignas(常量表达式) 或 _Alignas(类型名)。
 * 类型形态以"类型关键字或 typedef 名开头"识别——sizeof/_Alignof 开头的是
 * 常量表达式（它们也是关键字），必须排除。值须为正（否则诚实拒绝）。 */
static int const_eval(Node*n, tri_wide*out);
static int alignas_arg(void){
    int ln=cur()->line;
    int a=0;
    expect("(");
    if(((atk(TK_KW)&&!at("sizeof")&&!at("_Alignof"))
        ||(atk(TK_ID)&&typedef_find(cur()->s)))){
        Type*aatd=NULL; (void)parse_type_adt(&aatd,NULL,NULL,NULL);   /* C3：串只喂 aty 诊断；对齐随 adt */
        a=ty_align_of(aatd);
    } else {
        Node*e=parse_expr();
        tri_wide v=0;
        if(!const_eval(e,&v)){
            cx_errorf("L%d: error: _Alignas argument must be an integer constant expression\n",ln); v=9;
        }
        a=(int)v;
    }
    expect(")");
    if(a<=0){
        cx_errorf("L%d: error: alignment must be positive\n",ln); a=9;
    }
    return a;
}
static void alignas_trailing(void){ if(accept("_Alignas")) SYM.LAST_TYPE_ALIGN=alignas_arg(); }

/* P1.4c：声明/typedef 的字符串类型经 Type ADT 规范化；无法解析的
 * 旧形态（如 va_list）原样保留。 */

/* P1.4d：用 decl_parse 接住“指针/名字/数组”声明符；遇到函数参数表、
 * 函数指针等复杂形态返回 0，由旧路径兜底。 */
static int parse_decl_simple_adt(Type *base, char **out_ty, char **out_name,
                                 int *out_empty, Type **out_adt)
{
    TOK_SAVE();
    int nd=0, pos=0, empty=0, i, compound=0;
    DeclToken dt[16];
    DeclResult r;
    char *ty;
    while(!atk(TK_EOF)){
        Token *t=cur();
        if(at(",")||at("=")||at(";")||at("{")) break;
        if(at("(")) goto fail;                  /* 函数/函数指针：旧路径 */
        if(at("*")){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_STAR; dt[nd].text=NULL;
            dt[nd].num=0; dt[nd].type=NULL; nd++; compound=1; take(); continue;
        }
        if(atk(TK_KW) && t->s && (!strcmp(t->s,"const")
                || !strcmp(t->s,"volatile") || !strcmp(t->s,"restrict"))){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_QUAL; dt[nd].text=t->s;
            dt[nd].num=0; dt[nd].type=NULL; nd++; take(); continue;
        }
        if(at("[")){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_LBRACK; dt[nd].text=NULL;
            dt[nd].num=0; dt[nd].type=NULL; nd++; compound=1; take();
            if(atk(TK_NUM)){
                Token *n=cur();
                if(n->numw<=0 || n->numw>TRI_MAX_OBJ_BYTES) goto fail;
                if(nd>=16) goto fail;
                dt[nd].kind=DT_NUM; dt[nd].text=NULL;
                dt[nd].num=(long long)n->numw; dt[nd].type=NULL; nd++; take();
            } else if(at("]")) {
                empty=1;
            } else goto fail;
            if(!at("]")) goto fail;
            if(nd>=16) goto fail;
            dt[nd].kind=DT_RBRACK; dt[nd].text=NULL;
            dt[nd].num=0; dt[nd].type=NULL; nd++; take();
            continue;
        }
        if(atk(TK_ID)){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_IDENT; dt[nd].text=t->s;
            dt[nd].num=0; dt[nd].type=NULL; nd++; take(); continue;
        }
        goto fail;
    }
    if(!nd || !compound) goto fail;
    if(!decl_parse(CX.types,base,dt,nd,&pos,0,&r) || pos!=nd) goto fail;
    ty=type_to_string(r.type); /* TRV-TY-EXEMPT: decl-out-ty 声明产物类型串（B8 串层退役收口点） C4 */
    if(!ty) goto fail;
    *out_ty=ty; *out_name=(char*)r.name; *out_empty=empty;
    if(out_adt) *out_adt=r.type;               /* 它构造的语义类型：基类型带签名时（函数指针别名）随之带上 */
    TOK_DROP();                                /* 快路径成功：不回溯，保存槽作废 */
    return 1;
fail:
    for(i=0;i<nd;i++) { /* no owned payload in tokens */ }
    TOK_RESTORE();
    return 0;
}
/* 无符号整型判定（串层）。**全等**匹配——"unsigned*"（指针）不是无符号整数，
 * 不得用前缀匹配（指针算术/比较不因指向 unsigned 而改用无符号运算）。
 * 2026-12-05 起整型变体各有独立类型串，四个无符号串全部登记。 */
/* C23 位精度整数 _BitInt(N) / unsigned _BitInt(N)（2026-12-05，N=1..64）。
 * 表示与 tri-tcc 第二列一致：**对象里存 n 位二补码原始位型**（非负 0..2^N−1）；
 * 读出即按符号性还原成数学值——寄存器里就是普通 45-trit 整数，此后运算/比较
 * 无需特殊处理（N≤64 的值域 −2^63..2^64−1 完全落在 45-trit 字内）。
 * 回绕点 = 存入 _BitInt 对象（store_mem*）、cast 到 _BitInt（eval N_CAST）、
 * 函数返回 _BitInt（N_RETURN）、静态初值（init_encode）。
 * 只认"恰为 _BitInt(N)"的串：带星号或方括号后缀的是指针/数组，不是位精度整数本身。 */
static tri_wide bitint_pow2(int n){ tri_wide v=1; for(int i=0;i<n;i++) v*=2; return v; }
/* 任意整数 → _BitInt(N) 的原始位型（v mod 2^N，非负）——编译期版本 */
static tri_wide bitint_raw_const(tri_wide v,int n){
    tri_wide m=bitint_pow2(n), r=v%m;
    return r<0?r+m:r;
}
static int is_ptr(const char*ty){ return ty&&ty[0]&&ty[strlen(ty)-1]=='*'; }
/* 真数组：带维度且不是"指向数组的指针"（int[3]* 是指针，大小仍是 9） */
static int is_array(const char*ty){
    return ty && strchr(ty,'[') && ty[strlen(ty)-1]!='*';
}
static void pointee(const char*ty,char*buf,size_t cap);   /* forward：所指类型写进调用方的缓冲 */

/* 柔性数组成员（int a[]、int a[][3]）：最外层维度为空（语义维度 < 0）。 */
static int is_flex_array(Type *t){
    return t&&type_kind(t)==TY_ARRAY&&type_array_len(t)<0;
}
static void struct_def_semi(const char*name){
    int isu=SYM.DEF_IS_UNION;                 /* union 布局：成员一律偏移 0，尺寸=最大成员 */
    int tg=-1;
    StructDef sd={0};
    sd.is_union=isu;
    /* 标签先登记（体内自引用指针可见）；布局挂在唯一名 uname 上：块作用域的
     * `struct S { … }` 遮蔽文件作用域的 struct S，两者类型串不同（"struct S@n"） */
    if(name&&*name&&strncmp(name,"__anon",6)){
        tg=tag_declare(name,isu?1:0,cur()->line,1); sd.name=strdup(tag_uname(tg)); }
    else sd.name=strdup(name);              /* 匿名：__anonN 本身已唯一，不进标签表 */
    expect("{");
    int pos=0, maxaln=9;                                /* 成员对齐最大值（__tint2=4 档时 4） */
    while(!at("}")){
        int mln=cur()->line, m0=LEX.IPOS;   /* S4：整轮没吃记号（文件尾/失步）即停 */
        Type *mty_adt=NULL, *mty_ldt=NULL;   /* 成员说明符的语义类型 / 布局类型（M2-3a B1 / M2-3b C1） */
        int mty_nstars=0;                /* 类型名之后吸收的星号个数（首声明符的 '*' 已并入 mty） */
        char mbase[256];
        char*mty=parse_type_adt(&mty_adt,&mty_ldt,&mty_nstars,mbase);
        int malign=SYM.LAST_TYPE_ALIGN;                     /* 成员上的 _Alignas（C11 6.7.5） */
        SYM.MEMB_VOLATILE=SYM.LAST_TYPE_VOLATILE;
        /* 匿名 struct/union 成员（C11 6.7.2.1；2026-12-05）：`union { int b; int c; };`
         * 无声明符——其成员**注入外层聚合体**，按 s.b 直接访问。
         * 外层 struct：匿名聚合体按其对齐落位，成员偏移 = 基址 + 内部偏移；
         * 外层 union：一律偏移 0。 */
        if(at(":")){
            cx_errorf("L%d: error: bit-fields are not supported on TriRV (struct members are 9-tryte slots;"
                    " ADR-43) — use an int or _BitInt(N) member\n",mln); take(); (void)parse_assign();
        }
        if(at(";")){
            StructDef*an=struct_of(mty_adt);   /* M3-3b B3-a：语义键（这里说明符是聚合体，手上有它的 Type*） */
            if(!an){
                cx_errorf("L%d: error: declaration does not declare anything"
                        " (anonymous member must have struct or union type)\n",mln); take(); continue;
            }
            take();
            { int aaln=an->aln>0?an->aln:9;
              if(malign){
                  (void)align_effective(an->name,malign,ty_align_of(an->adt),mln);   /* 降对齐 → 拒绝；C3：语义对齐 */
                  aaln=natural_lcm(aaln,malign);
                  sd.layout_fix=1;
              }
              int abase=isu?0:((pos+aaln-1)/aaln)*aaln;   /* 匿名成员自身的落位（union 内恒 0） */
              if(aaln>maxaln) maxaln=aaln;
              sd.layout_fix=1;                /* 注入成员重叠：ADT 布局以本表为准 */
              /* 记组：初始化时匿名 struct/union 整体算一个槽（C11 6.7.9——匿名 union 只吃
                 一个初始化式，落首成员；此前注入后无从分辨，`{1,2,3,{4,5}}` 把 {4,5} 喂给了
                 同组的第二个成员） */
              {   int g=sd.nanon+1; int *no; Type **na;
                  no=realloc(sd.anon_off,(size_t)g*sizeof(int));
                  if(!no){ fprintf(stderr,"trirv_cc: out of memory（匿名成员组）\n"); exit(125); }
                  sd.anon_off=no;
                  na=realloc(sd.anon_adt,(size_t)g*sizeof(Type*));
                  if(!na){ fprintf(stderr,"trirv_cc: out of memory（匿名成员组）\n"); exit(125); }
                  sd.anon_adt=na;
                  sd.anon_off[g-1]=abase; sd.anon_adt[g-1]=an->adt; sd.nanon=g; }   /* B2：组的类型 = 匿名聚合体自身 */

              for(int k=0;k<an->nm;k++){
                  GROW(sd.m,sd.cap,sd.nm,Member);
                  sd.m[sd.nm].name=an->m[k].name;
                  sd.m[sd.nm].ty=an->m[k].ty;
                  sd.m[sd.nm].adt=an->m[k].adt;
                  sd.m[sd.nm].anon=sd.nanon;
                  sd.m[sd.nm].off=abase+an->m[k].off;   /* 内部成员保留相对偏移：
                                                          union { struct { lo; hi; }; } 的 hi 在 9 */
                  sd.nm++;
              }
              if(isu){ if(an->size>pos) pos=an->size; }
              else pos=abase+an->size; }
            continue;
        }
        /* 成员多声明符（批次 6.3a：musl FILE 的 `*rpos, *rend;` 面）——
         * 与局部多声明符同语义：后续声明符自带 `*`/数组维度逐个展开。
         * 基础类型的星号已由 parse_type 吃掉，此处只补本声明符自带的。 */
        int mfirst=1;
        Type *mbase_adt=type_peel_ptr(mty_adt,mty_nstars);   /* 其余声明符的基类型（语义） */
        Type *mbase_ldt=type_peel_ptr(mty_ldt,mty_nstars);   /* 对应的布局类型 */
        for(;;){
            char *mty2, *mn;
            Type *gadt=NULL;              /* 成员的语义类型：文法给出（函数指针带签名），简单声明符在下面按构造给出 */
            Type *dbase=mfirst?mty_adt:mbase_adt;
            if(at_complex_declarator()||(dbase&&type_kind(dbase)==TY_FUNC&&!fn_alias_direct())){
                /* 括号嵌套 / 函数类型别名的成员声明符（M2-3a B1）：递归下降文法。布局走下面同一段代码，
                   语义类型带函数签名。此前这里字面匹配 ( * 名 )、跳过参数表、成员记 int* 型且 adt 为空——
                   musl FILE 的 `size_t (*read)(…)` 与 C++ 前端降级出的虚表槽位都走这里。 */
                DclInfo di;
                if(!decl_parse_dcl(dbase,mfirst?mty_ldt:mbase_ldt,0,0,&di)){
                    while(!at(";")&&!at("}")&&!atk(TK_EOF)) take();
                    break;
                }
                mfirst=0;
                if(di.fty){
                    cx_errorf("L%d: error: field '%s' is declared as a function type\n",mln,di.name?di.name:"?");
                    while(!at(";")&&!at("}")&&!atk(TK_EOF)) take();
                    break;
                }
                mty2=di.lty; mn=(char*)di.name;
                gadt=di.type;             /* 成员没有初始化式回填：空维度就是不完整数组类型，照常带类型 */
                goto member_reg;          /* 数组 / 函数后缀已由文法解析完 */
            }
            int stars=0;
            while(accept("*")) stars++;
            while(accept_qual()){ }                   /* int * restrict p; */
            /* 首声明符的星号已在 parse_type 并入 mty；后续声明符从
             * 去尾星号的基类型起步（int *a, *b 的 b 也是 int*）。 */
            Type *msb=mfirst?mty_adt:mbase_adt;   /* 本声明符的语义基类型（声明符自带的 '*' 之后） */
            Type *mbl;                             /* 说明符类型自身是数组时的布局基类型（维度按构造叠加） */
            Dims md; dims_init(&md);               /* 成员的数组维度（书写顺序） */
            for(int k=0;k<stars&&msb;k++) msb=type_ptr(CX.types,msb,0);
            if(mfirst){ mty2=mty; mbl=dcl_arr_base(mty_ldt,0); mfirst=0; }
            else {
                mty2=strdup(mbase);
                for(int k=0;k<stars;k++){
                    char b2[256]; snprintf(b2,sizeof(b2),"%s*",mty2);
                    mty2=strdup(b2);
                }
                mbl=dcl_arr_base(mbase_ldt,stars);
            }
            mn=take_name(cur()->line);
            if(at(":")){                    /* 位域：命名成员形态 */
                cx_errorf("L%d: error: bit-fields are not supported on TriRV (struct members are 9-tryte slots;"
                        " ADR-43) — use an int or _BitInt(N) member\n",mln); take(); (void)parse_assign();
            }
            /* 成员数组维度必须走 dim_text（TK_NUM 的 s 字段为 NULL——
             * cur()->s 直取会得到 "char[(null)]"→bytes=0，审计侧案发点） */
            for(;;){
                if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }  /* [[attr]] */
                if(!accept("[")) break;
                char cnt[32]="";
                if(!at("]")) array_dim_text(cnt,sizeof(cnt));
                expect("]");
                dims_push(&md,*cnt?(long long)atoi(cnt):-1);
                char buf[96]; snprintf(buf,sizeof(buf),"%s[%s]",mty2,cnt);
                mty2=strdup(buf);
            }
            /* 说明符类型是数组别名（typedef int G[2][3]; struct S { G g[2]; }）：成员是 2 个 G，int[2][2][3] */
            if(mbl&&md.n){ char *ps=dims_print(mbl,md.v,md.n); if(ps) mty2=ps; }
            /* 简单声明符的语义类型按构造给出（M2-3b C1-2）：星号与维度套在说明符类型上，不再从布局串反推 */
            gadt=dims_fold(msb,md.v,md.n);
            dims_free(&md);
member_reg:
            /* 柔性数组成员（C99 6.7.2.1p16；2026-12-05）：`int a[];`——空首维、尺寸 0、
               只能是 struct 的最后一个成员（union 里非法）。存储由调用方按需多给
               （malloc(sizeof(struct F)+n*elem)）。此前 ty_bytes("int[]") 直接炸在
               "object size exceeds limit"。 */
            if(is_flex_array(gadt)){                 /* M3-3b B4-a：语义判定（原：首维 [] 且尾非 '*'） */
                int fln=cur()->line;
                if(isu){
                    cx_errorf("L%d: error: flexible array member '%s' in a union\n",fln,mn?mn:"?");
                }
                if(!(at(";")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"}"))){
                    cx_errorf("L%d: error: flexible array member '%s' must be the last member\n",
                            fln,mn?mn:"?");
                }
                if(sd.nm==0){
                    cx_errorf("L%d: error: flexible array member '%s' in a struct with no other members\n",
                            fln,mn?mn:"?");
                }
            }
            { Type *ibad=incomplete_agg(gadt);              /* 成员类型必须完整（C11 6.7.2.1p3）；按语义类型判 */
              if(ibad){
                char *ib=ty_print(ibad);
                cx_errorf("L%d: error: field '%s' has incomplete type '%s'\n",mln,mn?mn:"?",ib?ib:"?"); free(ib);
              } }
            int aln = (gadt&&type_kind(gadt)==TY_TINT2) ? 4 : 9;      /* __tint2 4-对齐档（C2 方案 A），
                                                               其余成员仍 9-对齐（ABI §6） */
            if(malign){
                /* _Alignas(N)：N < 成员类型自然对齐 = 约束违例；否则槽对齐 = lcm(基础槽, N)
                 * （char _Alignas(8) → 72，与 tri-tcc 同规则） */
                (void)align_effective(mn,malign,ty_align_of(gadt),mln);   /* C3：语义对齐 */
                aln=natural_lcm(aln,malign);
                sd.layout_fix=1;
            }
            int off=isu?0:((pos+aln-1)/aln)*aln;
            if(aln>maxaln) maxaln=aln;
            int flexm = is_flex_array(gadt);
            int msz=flexm?0:obj_size(gadt);                /* 柔性数组成员：不占尺寸；M3-3b B3-b：按语义类型取尺寸 */
            if(flexm) sd.layout_fix=1;                      /* ADT 把 0 尺寸当 9：布局以本表为准 */
            if(isu){ if(msz>pos) pos=msz; } else pos=off+msz;
            GROW(sd.m,sd.cap,sd.nm,Member);
            sd.m[sd.nm].name=mn; sd.m[sd.nm].ty=mty2; sd.m[sd.nm].off=off; sd.m[sd.nm].anon=0;
            { Type *madt=gadt;                      /* 文法或按构造给出；为空只可能是说明符给不出类型 */
              if(SYM.MEMB_VOLATILE&&madt) madt=type_apply_volatile(madt);
              sd.m[sd.nm].adt=madt; }
            sd.nm++;
            if(getenv("TRV_MEMB")) fprintf(stderr,"[memb-def] %s ty='%s' off=%d bytes=%d\n",mn,mty2?mty2:"(null)",off,msz);
            skip_attr();                              /* 成员声明符后的属性 */
            if(!accept(",")) break;
        }
        expect(";");
        if(m0==LEX.IPOS) break;
    }
    expect("}"); skip_attr();                          /* } __attribute__((…)) */

    sd.size=((pos+maxaln-1)/maxaln)*maxaln;   /* 尺寸按 maxalign 圆整（含 __tint2
                                                 成员的结构体 4-圆整，其余 9-圆整） */
    sd.aln=maxaln;                             /* 聚合体对齐要求（_Alignas 成员可抬高） */
    sd.ikey=struct_key(sd.is_union,sd.name);   /* M3-3b B1：布局表整数键（匿名 __anonN 同样登记，与旧串键同判） */
    if(getenv("TRV_MEMB")) fprintf(stderr,"[sdef] %s size=%d nm=%d pos=%d\n",sd.name,sd.size,sd.nm,pos);
    GROW(SYM.STRUCTS,SYM.CAPSTRUCT,SYM.NSTRUCT,StructDef);
    SYM.STRUCTS[SYM.NSTRUCT++]=sd;
    if(tg>=0) SYM.SE[tg].udef=1;
    (void)struct_type_of(&SYM.STRUCTS[SYM.NSTRUCT-1]);   /* 定义完成即登记进 Type ADT */
}
/* typedef 名解引用（批次 6.3a：musl FILE 经 `typedef struct _IO_FILE FILE;`
 * 使用——成员访问按别名查不到结构体，先解一层 typedef） */
/* 去掉最外层 [n]：int[5] -> int；int[3][4] -> int[4]；int[6]*[2] -> int[6]*。
 * 最外层的维度组是**结尾那段连续维度组的第一组**，不能笼统取第一个 '['：打印口径（type_to_string）是
 * 元素类型串 + 维度组序列、外维在前，元素类型自身是数组时维度组直接续在后面（int[2][3] 是「2 个 int[3]」），
 * 是指向数组的指针时中间隔一个 '*'（int[6]*[2] 是「2 个 int[6]*」）。取第一个 '[' 会把 int[6]*[2] 的
 * 元素类型取成 int*[2]，「指向数组的指针」数组的初始化式从第 2 项起就存错位置。
 * M3-3b B3-b：array_count（同一回扫取首维）已退役，数组首维一律读语义维度 type_array_len。 */
static char* array_elem(const char*ty){
    const char*b=NULL, *e;
    size_t n=ty?strlen(ty):0;
    char*out;
    if(n&&ty[n-1]==']'){
        while(n>0&&ty[n-1]==']'){
            while(n>0&&ty[n-1]!='[') n--;
            if(n==0){ n=0; break; }             /* 括号不配平：不是类型串 */
            b=ty+n-1; n--;
        }
    }
    if(!b) return strdup(ty);
    e=strchr(b,']');
    out=malloc(strlen(ty)+1);
    memcpy(out,ty,(size_t)(b-ty)); out[b-ty]=0;
    if(e&&e[1]) strcat(out,e+1);
    return out;
}
static void pointee(const char*ty,char*buf,size_t cap){
    if(!is_ptr(ty)){ snprintf(buf,cap,"%s",ty?ty:""); return; }
    snprintf(buf,cap,"%s",ty);
    buf[strlen(buf)-1]=0;
}
/* 十进制串 → tri_wide；只接受纯数字（维度由 array_dim_text 校验生成）。
 * 超 TRI_MAX_OBJ_BYTES 即视为非法，防 int 截断/乘积溢出。 */
static int dec_tri(const char*p,tri_wide*out){
    tri_wide v=0; const char*start=p;
    if(!p||!*p) return 0;
    for(;*p&&*p!=']';p++){
        if(*p<'0'||*p>'9') return 0;
        int d=*p-'0';
        if(v > (TRI_MAX_OBJ_BYTES-d)/10) return 0;
        v=v*10+d;
    }
    if(p==start) return 0;
    *out=v; return 1;
}
static tri_wide ty_bytes_w(const char*ty,int*ok){
    if(!ty) return 9;
    /* C3b：桥优先——Type ADT 接管全部尺寸（标量/复合/静态数组递归）；布局表
       与串层递归只兜空结构(size=0)与桥未解码的残量。CX.types 自 main 起恒非空。 */
    Type *adt=type_from_string(CX.types,ty,struct_type_cb); /* TRV-TY-EXEMPT: decode 尺寸解码唯一入口（ty_bytes_w） C4 */
    if(adt && type_kind(adt)!=TY_VOID && type_size(adt)>0)
        return (tri_wide)type_size(adt);
    if(is_array(ty)){
        char*el=array_elem(ty);
        const char*b=strchr(ty,'[');
        tri_wide n=0;
        if(!b || !dec_tri(b+1,&n) || n<=0 || n>TRI_MAX_OBJ_BYTES){
            free(el); *ok=0; return 0;
        }
        tri_wide es=ty_bytes_w(el,ok);
        free(el);
        if(!*ok || es<=0 || n > TRI_MAX_OBJ_BYTES/es){ *ok=0; return 0; }
        return n*es;
    }
    StructDef*sd=struct_find(ty);   /* 空结构 size=0：桥的 >0 门放不到，布局表兜 */
    if(sd){
        if(sd->size<0 || sd->size>TRI_MAX_OBJ_BYTES){ *ok=0; return 0; }
        return sd->size;
    }
    return 9;
}
/* 尺寸合法化：越限 / 非法维度即报错退出（ty_bytes 与语义版 obj_size 同一条检查）。 */
static int size_checked(tri_wide n,int ok){
    if(!ok || n<0 || n>TRI_MAX_OBJ_BYTES){
        fprintf(stderr,"object size exceeds limit %d (or invalid array dimension)\n",
                TRI_MAX_OBJ_BYTES);
        exit(1);
    }
    return (int)n;
}
static int ty_bytes(const char*ty){
    int ok=1; return size_checked(ty_bytes_w(ty,&ok),ok);
}
/* 对象尺寸（语义版，M3-3b B3-b）：ty_bytes_w 的同口径回退——ADT 正尺寸 → 数组按元素递归 → 布局表
 * 尺寸（空结构 size=0）→ 9；语义缺席按 9。给没有类型串的调用点用（成员布局）。尺寸解码入口
 * ty_bytes 的输入本身就是类型串（TRVO 导入 / 指针步长哨兵 / VMT 参数块），仍在。 */
static tri_wide obj_size_w(Type *t,int *ok){
    StructDef *sd;
    long long n;
    tri_wide es;
    if(!t) return 9;
    if(type_kind(t)!=TY_VOID&&type_size(t)>0) return (tri_wide)type_size(t);
    if(type_kind(t)==TY_ARRAY){
        n=type_array_len(t);
        if(n<=0||n>TRI_MAX_OBJ_BYTES){ *ok=0; return 0; }
        es=obj_size_w(type_base(t),ok);
        if(!*ok || es<=0 || n > TRI_MAX_OBJ_BYTES/es){ *ok=0; return 0; }
        return (tri_wide)n*es;
    }
    sd=struct_of(t);
    if(sd){
        if(sd->size<0 || sd->size>TRI_MAX_OBJ_BYTES){ *ok=0; return 0; }
        return sd->size;
    }
    return 9;
}
static int obj_size(Type *t){
    int ok=1; return size_checked(obj_size_w(t,&ok),ok);
}

    /* 0.1.16：原型返回类型/变参——
    per-file 编译与 imported 变参函数调用都要用（旧实现只有定义进 FNRETS） */

/* 函数 name 的返回类型串，同一口径；没见过的名字返回 NULL。 */
static const char *fn_ret_type_now(const char *name){
    int k;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) return symfn_rettype(k);
    for(k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name)) return SYM.PROTRETS[k];
    return NULL;
}

/* 函数声明/定义处的链接（C11 6.2.2p4/p7；2026-12-06 M2-2/S2）。此前原型表不记 static：`static int g(void);`
 * 之后的 `int g(void){…}` 被当外部导出，与另一 TU 的同名外部函数同链报假 duplicate function。
 *  - 原型带 static：登记为内部链接，只增不减（`extern` 原型不改已确定的链接）；若此前有过不带 static
 *    的原型或定义，是内外链接混用（UB）——照 clang 报错。原型表只收本源码里的原型，TRVO 导入的函数
 *    不在其中，所以「一个 TU 的外部 g 与另一个 TU 的 static g 并存」的合法写法不受影响。
 *  - 定义：原型登记过 static 就是内部链接；自带 static 而原型都没带 static，同样报错。 */
static int fn_defined_external(const char *name){
    for(int i=0;i<SYM.NFN;i++) if(symfn_has_fbody(i)&&!symfn_is_static(i)&&!strcmp(symfn_name(i),name)) return 1;
    return 0;
}
static int fn_link_static(const char *name,int fn_static){
    int seen=0, ps=0;
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)){ seen=1; ps=SYM.PROTSTATIC[i]; break; }
    if(ps) return 1;
    if(fn_static&&(seen||fn_defined_external(name))){
        cx_errorf("error: static declaration of '%s' follows non-static declaration\n",name);
    }
    return fn_static;
}



static Global* global_find(const char*name);

static const int GBASE = 200;            /* 全局区起始 tryte 地址（避开零页与低地址暂存） */
static int typeof_align_ok(const char*name){
    if(!name) return 1;
    for(int i=0;i<SYM.NALGN;i++) if(!strcmp(SYM.ALGN+(size_t)i*64,name)) return 0;
    { Global*ga=global_find(name); if(ga&&ga->align) return 0; }
    return 1;
}
static Global* global_find(const char*name){
    for(int i=0;i<SYM.NGLOB;i++) if(!strcmp(SYM.GLOBS[i].name,name)) return &SYM.GLOBS[i];
    for(int i=0;i<SYM.NHGLOB;i++) if(!strcmp(SYM.HGLOB[i].name,name)) return &SYM.HGLOB[i];
    return NULL;
}

/* 裸名字调用 name(...) 是不是经函数指针：解析期语法上分不出，按名字的可见声明判断——
 * 局部/形参的同名对象优先（遮蔽函数）；其次是本文件的定义/原型，那是函数；再是全局对象
 * （函数指针全局）；都不是 = 没声明过的外部函数，按未知签名放行。 */
static int fsem_via_fnptr(const char *name){
    if(ptype_is_param(name)) return 1;
    if(fn_ret_type_now(name)) return 0;
    return global_find(name)!=NULL;
}
static int is_weakg(const char*n){
    for(int i=0;i<SYM.NWEAKG;i++) if(!strcmp(SYM.WEAKG_NAMES[i],n)) return 1;
    return 0;
}
static void weakg_add(const char*n){
    GROW(SYM.WEAKG_NAMES,SYM.CAPWEAKG,SYM.NWEAKG,sizeof(char*));
    SYM.WEAKG_NAMES[SYM.NWEAKG++]=strdup(n);
}

/* T11 AMP 共享页窗口：guest 以 `int __amp_shared[N];`（N*9 ≤ 64 tryte）
 * 声明保留符号，地址固定在地址空间顶部窗口（双 VM 常量一致）。
 * 非 AMP 运行（单实例）窗口照常可读写——语义退化为普通内存。 */
/* 0.1.20：不能用 1<<20 表示 2^20——本征方言 << 是 ×3^k。
 * VM 内存 64 MiB（C/PyVM 同），AMP 共享窗固定地址空间顶部 64 tryte；
 * 编译器保留符号地址必须与 vm 的 MEMSZ-64 同步。 */
#define AMP_SHARED_BASE (67108864-64)
#define AMP_SHARED_SZ   64
static int amp_reserved(const char*n){ return !strcmp(n,"__amp_shared"); }

static Global* global_add(const char*name,char*ty,int size,Node*init,Type *adt){
    /* A3 同名合并（2026-11-22，C file-scope tentative/common 语义）：
     * - 双方均有初值 → 重复定义，诚实报错；
     * - 单方有初值 → 初值方为准（tentative 让位，槽共用）；
     * - 双方 tentative → 合并一块，尺寸取大。
     * 坑实录：旧实现同名全局各得一块独立存储且无报错——跨单元读写静默不同步
     * （R2 实证：库 GLOB hex=42 与主 tentative 零条目并存，两路读不一致）。 */
    Global*ex=global_find(name);
    if(ex){
        int ex_init=(ex->init!=NULL);
        int nw_init=(init!=NULL);
        if(ex_init && nw_init && !ex->weak){
            fprintf(stderr,"link error: duplicate global '%s'（双方均有初始化）\n",name);
            exit(1);
        }
        if(size>ex->size) ex->size=size;        /* common 模型：尺寸取大 */
        if(nw_init && (!ex_init || ex->weak)){  /* 弱让位：新强定义接管（弱标记清除） */
            ex->init=init; ex->weak=0;
        }
        if(adt) ex->adt=adt;                    /* 语义类型由声明处按构造给出（M2-3b C1-2）；空 = 保持原样 */
        return ex;
    }
    GROW(SYM.GLOBS,SYM.CAPGLOB,SYM.NGLOB,Global);
    Global*g=&SYM.GLOBS[SYM.NGLOB++];
    memset(g,0,sizeof(*g));
    /* 坑实录（T9b 根因）：ty 必须 strdup——TRVO 导入传栈上 char[128] 行缓冲，
       后续行复用即悬垂（类型变垃圾字节 → ty_bytes 塌成 9 → 数组全局互相
       重叠 → SD_E 常量被踩 → ec 初始化循环边界永假 → 直链自旋）。
       既有调用方（声明路径）早已 strdup，仅导入路径裸传——修在此处防御全部来路。 */
    g->name=strdup(name); g->ty=ty?strdup(ty):NULL; g->size=size; g->init=init;
    g->adt=adt;                                /* 声明处按构造给出；TRVO 导入处从线上的类型串取；其余为空 */
    /* ty 可为 NULL：HIR 装载（--hir）的全局只带语义类型 adt，不建类型串通道
       （STD-TRV-SELFHOST-03 的 bridge 棘轮）；.trv 产出路径不读 ty 串 */
    if(getenv("TRV_TYPE_ASSERT") && g->adt && size>0
       && (int)type_size(g->adt)!=size){
        fprintf(stderr,"TYPE MISMATCH global '%s' ty=%s size=%d adt=%u\n",
                g->name,g->ty,size,type_size(g->adt));
        exit(3);
    }
    if(amp_reserved(name)) g->addr=AMP_SHARED_BASE;   /* 保留符号：地址固定，见 assign_glob_addrs */
    return g;
}
/* 45-trit 字 -> 9 tryte 数据。不能用 v % 3^45 归一：guest 的 tri_wide=long
 * 是 45-trit 有符号容器，3^45 本身会回绕成 0（stage2 在第一个数值全局
 * PW 的 enc_word 处 SIGFPE 的根因）。逐位除 243 取余，负值按 C 截断
 * 余数归一，等价于 45-trit 补码的低 9 位。 */
static void enc_word(tri_wide v,unsigned char*d,int nbytes){
    tri_wide vv=v;
    for(int b=0;b<nbytes&&b<9;b++){
        tri_wide r=vv%243;
        if(r<0) r+=243;                 /* C 余数向零截断，负数要归一到 [0,243) */
        d[b]=(unsigned char)r;
        vv=(vv-r)/243;                  /* 关键：不能直接 vv/243——-1/243=0，
                                         * 会把 -1 编成 {242,0,...} 而不是全 2
                                         * （全局 static int x=-1; x<0 曾为假）。 */
    }
}
/* ===================== 静态初值的常量折叠 =====================
 * 文件作用域对象与 static 局部对象的初值必须是常量表达式。2026-12-04 前只认
 * 三种形态（整数字面量 / 取负字面量 / 取全局地址与数组名），`int *p=&g;`
 * `T *p=(T*)0;` `2+3` `(char*)"s"` `&a[2]` 一律报"必须是编译期常量"
 * （40 例基本形态探针仅 13 例可编译，tri-tcc 40/40）。这里按运行期指令
 * 同一口径折叠（见 emit_shl_k / N_BIN / N_CAST 处的注释）：
 *   + - * / %   值运算；DIV/REM 向零截断，除零报错
 *   & | ^       逐 trit min / max / (a+b) mod 3（TAND/TOR/XOR；操作数是 3^45
 *               补码的普通 3 进制数字串，不是平衡三进制数字）
 *   ~           逐 trit (2-t)（TNOT）
 *   << >>       ×3^k / ÷3^k 向零截断，k≥45 得 0
 *   比较 ! && ||  结果 0/1；三目按常量条件取支；cast 窄化同运行期
 * 地址常量：&全局 / 数组名 / &a[i] / &s.m / 成员数组 / 字符串字面量，可 ± 整数
 * （按被指对象尺寸缩放）。gen_glob_data 运行时全局与字符串地址已分配，直接写值。
 * 自举约束（L3）：折叠结果在宿主（__int128）与 guest（45-trit long）上必须
 * 逐值一致——这里不用 << & | ^ ~ 这些两端语义不同的运算符，只用 + - * / %
 * 与比较；中间值超出 45-trit 在宿主上诚实报错（guest 上本就回绕）。
 * 函数地址作初值（f / &f / (T)f，M2-3a B4）：记一条指向函数名的重定位，汇编结束、标签地址最终确定之后按
 * 标签地址回填（reloc_resolve）；TRVO 线上与对象地址同一条 RELOC 记录。仍不支持：函数地址参与算术或
 * 复合表达式、static 局部对象之间互相取址（gen_glob_data 时 LocVar 尚未建立）。 */
static Type *expr_type_adt(Node*n);
static int type_is_uint_t(Type*t);
static int is_known_fn(const char*name);
static int find_label(const char*n);
static tri_wide s_pow3(int k){ tri_wide p=1; while(k-->0) p*=3; return p; }
static tri_wide s_half(void){                     /* (3^45-1)/2 = 3^44 + Σ3^i(i<44) */
    tri_wide h=0; for(int i=0;i<44;i++) h=h*3+1;
    return s_pow3(44)+h;
}
/* 45-trit 补码的低 45 位 → 普通 3 进制数字（0..2）。负数靠"补 3 再取模"落到
 * 0..2：-1 → 全 2。与 enc_word 同一手法（宿主/guest 逐值一致）。 */
static void s_digits(tri_wide v,unsigned char*d){
    for(int i=0;i<45;i++){
        tri_wide r=v%3; if(r<0) r+=3;
        d[i]=(unsigned char)r;
        v=(v-r)/3;
    }
}
/* 数字串 → 有符号值。首位 0 即非负，Horner 累加不超上限；首位 1/2 为负数
 * （值 = 数字串 - 3^45），幅值 = Σ(2-d_i)3^i + 1，同样 Horner 累加——
 * 两端都不需要装下 3^45。 */
static tri_wide s_pack(const unsigned char*d){
    tri_wide acc=0;
    if(d[44]==0){
        for(int i=43;i>=0;i--) acc=acc*3+d[i];
        return acc;
    }
    for(int i=43;i>=0;i--) acc=acc*3+(2-d[i]);
    return -(acc+1);
}
/* mode 0=min(TAND) 1=max(TOR) 2=(a+b) mod 3(XOR) */
static tri_wide s_tritop(int mode,tri_wide a,tri_wide b){
    unsigned char da[45],db[45],dr[45];
    s_digits(a,da); s_digits(b,db);
    for(int i=0;i<45;i++){
        int x=da[i],y=db[i];
        dr[i]=(unsigned char)(mode==0?(x<y?x:y):mode==1?(x>y?x:y):(x+y)%3);
    }
    return s_pack(dr);
}
static void s_fail(Node*n,const char*why){
    fprintf(stderr,"UNSUPPORTED: 全局初始化 '%s' 不是常量表达式：%s（kind=%d sym=%s）\n",
            SYM.current_glob_name?SYM.current_glob_name:"?",why,n->k,n->s?n->s:"?");
    exit(2);
}
static void s_range(Node*n,tri_wide v){
    tri_wide h=s_half();
    if(v>h||v<-h) s_fail(n,"中间值超出 45-trit");
}
/* 整数常量经 cast 到 ctt 之后的收窄：静态折叠的 N_CAST（s_static）与含浮点字面量的整数常量
 * 求值（s_ival，B4.5-a）共用这一份口径——此前这段内联在 s_static 的 N_CAST 分支里。 */
static tri_wide s_cast_narrow(Type*ctt,int from_float,tri_wide v){
    if(ty_has_ptr(ctt)) return v;             /* 指针 cast 无操作 */
    return conv_narrow_const(ctt,from_float,v);
}
/* 指针/数组操作数所指对象的尺寸（同 addr_of / N_BIN 运行期口径） */
static int s_elemsize(Node*pn){
    Type *t=expr_type_adt(pn);
    Type *et=t?type_base(t):NULL;
    int es=et?(int)type_size(et):9;
    return es>0?es:9;
}
static int s_static(Node*n,SVal*out);
/* 取左值表达式的地址（常量）：out = 对象地址 + 偏移 */
static int s_addrn(Node*lv,SVal*out){
    memset(out,0,sizeof(*out));
    if(lv->k==N_VAR){
        Global*g=global_find(lv->s);
        if(!g){
            if(is_known_fn(lv->s)) s_fail(lv,"函数地址参与算术或复合表达式作数据初值暂不支持（只支持 f / &f / 强转）");
            return 0;
        }
        out->sym=g; return 1;
    }
    if(lv->k==N_ADDR) return s_addrn(lv->e,out);
    if(lv->k==N_DEREF||lv->k==N_CAST) return s_static(lv->e,out);   /* *p 的地址 = p 的值；指针 cast 无操作 */
    if(lv->k==N_INDEX){
        Type *bt=expr_type_adt(lv->l);
        if(!(bt&&type_kind(bt)==TY_ARRAY)){       /* 指针常量[下标] */
            if(!s_static(lv->l,out)) return 0;
        } else if(!s_addrn(lv->l,out)) return 0;
        SVal ix; if(!s_static(lv->r,&ix)) return 0;
        if(ix.sym) s_fail(lv,"下标不是整数常量");
        out->v+=ix.v*s_elemsize(lv->l);
        return 1;
    }
    if(lv->k==N_MEMBER){
        Type *bt=expr_type_adt(lv->l);
        if(lv->arrow){ if(!s_static(lv->l,out)) return 0; if(bt) bt=type_base(bt); }
        else if(!s_addrn(lv->l,out)) return 0;
        int off=-1;
        TypeStruct *sd=bt?type_struct_info(bt):NULL;
        if(sd){
            for(int i=0;i<sd->nfields;i++)
                if(sd->fields[i].name&&!strcmp(sd->fields[i].name,lv->s)){
                    off=(int)sd->fields[i].offset; break;
                }
        }                                   /* C1-2 起结构体定义即登记进 Type ADT，串回退已死（桥接清零批） */
        if(off<0) s_fail(lv,"未知成员");
        out->v+=off;
        return 1;
    }
    return 0;
}
/* 常量表达式求值。返回 1 表示 out 有效；0 表示不是常量（调用方保留原报错）。 */
static int s_static(Node*n,SVal*out){
    memset(out,0,sizeof(*out));
    if(!n) return 0;
    switch(n->k){
    case N_NUM: out->v=n->numw; return 1;
    /* 字符串字面量 = 地址（strings_walk 已分配）。记下是哪条串：init_encode 据此写重定位
       （"…"+3 这类地址常量经这里折叠，sym 为空，只有这里知道它指向字符串）。 */
    case N_STR: SYM.SVAL_STRSYM=n->strsym; SYM.SVAL_STRADDR=n->straddr; out->v=n->straddr; return 1;
    case N_VAR: {
        { tri_wide cv; if(named_const(n->s,&cv)){ out->v=cv; return 1; } }   /* constexpr / 枚举常量 */
        Global*g=global_find(n->s);
        if(!g){
            if(is_known_fn(n->s)) s_fail(n,"函数地址参与算术或复合表达式作数据初值暂不支持（只支持 f / &f / 强转）");
            return 0;
        }
        { Type *t=expr_type_adt(n);
          if(t&&(type_kind(t)==TY_ARRAY||type_kind(t)==TY_STRUCT||type_kind(t)==TY_UNION)){
              out->sym=g; return 1;              /* 数组/结构体右值 = 首地址 */
          }
        }
        s_fail(n,"读取了非常量对象的值");
    }
    case N_ADDR: return s_addrn(n->e,out);
    case N_INDEX: case N_MEMBER: case N_DEREF: {
        Type *t=expr_type_adt(n);
        if(t&&(type_kind(t)==TY_ARRAY||type_kind(t)==TY_STRUCT||type_kind(t)==TY_UNION))
            return s_addrn(n,out);
        return 0;
    }
    case N_SIZEOF:
        { Type *sof=n->cx?n->cx->fty:NULL;   /* C2-c */
          if(sof) out->v=(tri_wide)type_size(sof);
          else { Type *st=expr_type_adt(n->e); out->v=st?(tri_wide)type_size(st):9; } }
        return 1;
    case N_CAST: {
        SVal in; if(!s_static(n->e,&in)) return 0;
        if(in.sym){ *out=in; return 1; }
        { Type*st=expr_type_adt(n->e);
          out->v=s_cast_narrow(expr_type_adt(n), st&&type_is_float_t(st), in.v); }
        return 1;
    }
    case N_UN: {
        SVal in; if(!s_static(n->e,&in)) return 0;
        if(in.sym){
            if(!strcmp(n->s,"-")||!strcmp(n->s,"!")||!strcmp(n->s,"~")) s_fail(n,"对地址做算术");
            *out=in; return 1;
        }
        tri_wide v=in.v;
        if(!strcmp(n->s,"-")) v=-v;
        else if(!strcmp(n->s,"!")) v=(v==0);
        else if(!strcmp(n->s,"~")){             /* TNOT：逐 trit (2-t) */
            unsigned char d[45]; s_digits(v,d);
            for(int i=0;i<45;i++) d[i]=(unsigned char)(2-d[i]);
            v=s_pack(d);
        }
        else if(strcmp(n->s,"+")) return 0;
        out->v=v; return 1;
    }
    case N_IF: {                                 /* 三目 cond ? a : b */
        SVal c; if(!s_static(n->cond,&c)||c.sym) return 0;
        return s_static(c.v?n->then:n->els,out);
    }
    case N_BIN: {
        const char*op=n->s;
        SVal l,r;
        if(!s_static(n->l,&l)||!s_static(n->r,&r)) return 0;
        int isadd=!strcmp(op,"+"), issub=!strcmp(op,"-");
        if(l.sym||r.sym){                        /* 地址 ± 整数 / 同对象地址相减 */
            if(!isadd&&!issub) s_fail(n,"地址只能参与 +/-");
            if(l.sym&&r.sym){
                if(!(issub&&l.sym==r.sym)) s_fail(n,"只有同一对象的地址才能相减");
                out->v=(l.v-r.v)/s_elemsize(n->l);
                return 1;
            }
            if(r.sym&&!isadd) s_fail(n,"整数不能减地址");
            {   SVal *a=l.sym?&l:&r, *b=l.sym?&r:&l;
                out->sym=a->sym;
                out->v=isadd?a->v+b->v*s_elemsize(l.sym?n->l:n->r)
                            :a->v-b->v*s_elemsize(l.sym?n->l:n->r);
            }
            return 1;
        }
        tri_wide av=l.v,bv=r.v;
        if(!strcmp(op,"&&")||!strcmp(op,"||")){
            out->v=!strcmp(op,"&&")?(av!=0&&bv!=0):(av!=0||bv!=0); return 1;
        }
        if(!strcmp(op,"<<")||!strcmp(op,">>")){
            if(bv<0) s_fail(n,"移位量为负");
            if(bv>4096) s_fail(n,"移位量过大");
            if(bv>=45||av==0){ out->v=0; return 1; }
            {   tri_wide p=s_pow3((int)bv);
                if(op[0]=='<'){
                    tri_wide lim=s_half()/p;
                    if(av>lim||av<-lim) s_fail(n,"左移结果超出 45-trit");
                    out->v=av*p;
                } else {
                    if(type_is_uint_t(expr_type_adt(n->l))&&av<0)
                        s_fail(n,"无符号负常量右移（需 3^45 补码原值，自举两端无法一致表达）");
                    out->v=av/p;                 /* SRA：÷3^k 向零截断 */
                }
            }
            return 1;
        }
        if(!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")){
            out->v=s_tritop(op[0]=='&'?0:op[0]=='|'?1:2,av,bv); return 1;
        }
        if((type_is_uint_t(expr_type_adt(n->l))||type_is_uint_t(expr_type_adt(n->r)))
           &&(av<0||bv<0)) s_fail(n,"无符号与负常量混合运算（需 3^45 补码原值）");
        if(!strcmp(op,"+")) out->v=av+bv;
        else if(!strcmp(op,"-")) out->v=av-bv;
        else if(!strcmp(op,"*")) out->v=av*bv;
        else if(!strcmp(op,"/")||!strcmp(op,"%")){
            if(bv==0) s_fail(n,"除数为零");
            out->v=!strcmp(op,"/")?av/bv:av%bv;
        }
        else if(!strcmp(op,"<")) out->v=av<bv;
        else if(!strcmp(op,">")) out->v=av>bv;
        else if(!strcmp(op,"<=")) out->v=av<=bv;
        else if(!strcmp(op,">=")) out->v=av>=bv;
        else if(!strcmp(op,"==")) out->v=av==bv;
        else if(!strcmp(op,"!=")) out->v=av!=bv;
        else return 0;
        /* 宿主 __int128 不回绕：值域检查即足够；guest 45-trit 回绕后值域仍
           "合法"，再用符号矛盾/整除关系兜住（两端同一判定，结论一致）。 */
        if(!strcmp(op,"+")&&((av>0&&bv>0&&out->v<0)||(av<0&&bv<0&&out->v>0))) s_fail(n,"加法结果超出 45-trit");
        if(!strcmp(op,"-")&&((av>=0&&bv<0&&out->v<0)||(av<0&&bv>0&&out->v>0))) s_fail(n,"减法结果超出 45-trit");
        if(!strcmp(op,"*")&&av!=0&&out->v/av!=bv) s_fail(n,"乘法结果超出 45-trit");
        s_range(n,out->v);
        return 1;
    }
    default: return 0;
    }
}
static void reloc_add(const char *gsym,int stridx,long long addend,unsigned char *d){
    if(!SYM.RELOC_CUR||!SYM.RELOC_BASE||!d||d<SYM.RELOC_BASE) return;
    GROW(SYM.RELOC,SYM.CAPRELOC,SYM.NRELOC,TReloc);
    SYM.RELOC[SYM.NRELOC].gname=SYM.RELOC_CUR; SYM.RELOC[SYM.NRELOC].off=(int)(d-SYM.RELOC_BASE);
    SYM.RELOC[SYM.NRELOC].stridx=stridx; SYM.RELOC[SYM.NRELOC].gsym=gsym; SYM.RELOC[SYM.NRELOC].addend=addend; SYM.NRELOC++;
}

/* 初始化表达式 -> tryte 数据。只接受编译期常量：
 *   标量/指针：整数常量（可负）；指针也可为字符串（strinit=1，地址后填）
 *   数组：{a,b,c} 逐元素；char 数组可整体 "abc"，不足补零（NUL 由 calloc 保证）
 *   其余常量表达式（算术/位运算/cast/地址常量）：交 s_static 折叠（见上）
 */
static Node*scalar_init_item(Node*init);       /* 定义在 addr_of 之前（标量复合字面量） */
static void istep_add(Type*adt,int off,Node*item){
    if(SYM.NISTEP>=SYM.CAPISTEP){
        SYM.CAPISTEP=SYM.CAPISTEP?SYM.CAPISTEP*2:64;
        SYM.ISTEPS=realloc(SYM.ISTEPS,(size_t)SYM.CAPISTEP*sizeof(InitStep));
        if(!SYM.ISTEPS){ fprintf(stderr,"trirv_cc: out of memory（初始化列表展开）\n"); exit(125); }
    }
    SYM.ISTEPS[SYM.NISTEP].adt=adt; SYM.ISTEPS[SYM.NISTEP].off=off; SYM.ISTEPS[SYM.NISTEP].item=item; SYM.NISTEP++;
}
/* 结构体的「初始化槽」（C11 6.7.9）：普通成员各占一槽；匿名 struct/union 成员的内部成员
   已注入本表（同一个 anon 组号），初始化时整体算一槽——匿名 union 只吃一个初始化式（落
   首成员），匿名 struct 按嵌套结构体的规则续填。 */
/* 槽的语义类型（M3-3b B2）：匿名组成员 → 匿名聚合体自身；其余 → 成员自己的类型。 */
static Type*slot_adt(StructDef*sd,int mi){
    int g=sd->m[mi].anon; return (g&&sd->anon_adt)?sd->anon_adt[g-1]:sd->m[mi].adt;
}
static int slot_off(StructDef*sd,int mi){
    int g=sd->m[mi].anon; return g?sd->anon_off[g-1]:sd->m[mi].off;
}
static int slot_next(StructDef*sd,int mi){
    int g=sd->m[mi].anon;
    if(g){ while(mi<sd->nm&&sd->m[mi].anon==g) mi++; return mi; }
    return mi+1;
}
/* 聚合体的标量叶子容量：数组 = 元素个数 × 元素容量；结构体 = 各槽容量之和（union 取
   首成员——无设计器时只初始化首成员）；标量 = 1；尺寸不可知（不完整数组）= -1。
 * M3-3b B2：只按 Type*（原类型串形参退役）；聚合体经 struct_of 反查布局表。 */
static int agg_cap(Type*adt){
    if(adt&&type_kind(adt)==TY_ARRAY){                 /* C2-e1：元素个数 = 尺寸比（不完整=0 → -1 同旧） */
        Type*et_t=type_base(adt);
        int es=(int)type_size(et_t); int c=es>0?(int)(type_size(adt)/es):0;
        if(c<=0) return -1;
        {   int ec=agg_cap(et_t); return ec<0?-1:c*ec; }
    }
    {   StructDef*sd=struct_of(adt);
        if(sd){
            if(sd->nm<=0) return 1;
            if(sd->is_union) return agg_cap(slot_adt(sd,0));   /* DEF-INIT-ANON-01：按首槽取（首成员可能是匿名组） */
            {   int n=0;
                for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)){
                    int c=agg_cap(slot_adt(sd,mi)); if(c<0) return -1; n+=c; }
                return n; } }
    }
    return 1;
}
/* 聚合体 adt（基址 off）内第 pos 个标量叶子的偏移与语义类型，pos ∈ [0, agg_cap(adt))。
 * M3-3b B2：只按 Type*（原返回类型串、经 str_intern 驻留的做法退役）。 */
static void agg_leaf(Type*adt,int off,int pos,int*loff,Type**lout){
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type*et_t=type_base(adt);
        int ec=agg_cap(et_t); int es=(int)type_size(et_t);
        agg_leaf(et_t, off+(ec>0?pos/ec:0)*es, ec>0?pos%ec:0, loff, lout);
        return;
    }
    {   StructDef*sd=struct_of(adt);
        if(sd){
            if(sd->is_union){ agg_leaf(slot_adt(sd,0), off+slot_off(sd,0), pos, loff, lout); return; }   /* DEF-INIT-ANON-01 */
            for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)){
                Type*sat=slot_adt(sd,mi);
                int c=agg_cap(sat); if(c<1) c=1;
                if(pos<c){ agg_leaf(sat, off+slot_off(sd,mi), pos, loff, lout); return; }
                pos-=c;
            } } }
    *loff=off; if(lout) *lout=adt;
}
/* 初始化项是否「整体作用于聚合体子对象 subty」：char 数组的字符串，或值类型为结构体/
   联合体/数组的表达式。花括号子列表不在此问（调用方按 N_INITLIST 直接判、递归展开）。 */
static int init_item_whole(Node*it,Type*subadt){
    if(it->k==N_STR){
        if(!(subadt&&type_kind(subadt)==TY_ARRAY)) return 0;
        {   Type*b=subadt; while(b&&type_kind(b)==TY_ARRAY) b=type_base(b);
            return b&&is_char_t(b); }
    }
    {   Type*t=expr_type_adt(it); TypeKind k=t?type_kind(t):TY_VOID;
        return k==TY_STRUCT||k==TY_UNION||k==TY_ARRAY; }
}

static int init_list_expand(Type*adt,int off,Node*list);   /* 前置：下面的游标助手与它互相递归 */
/* agg_cap 的「至少 1」版：游标推进时把尺寸不可知 / 0 字段的聚合体当一个叶子算。 */
static int agg_cap1(Type*adt){
    int c=agg_cap(adt); return c<1?1:c;
}
/* 聚合体 adt（基址 off）里含第 pos 个标量叶子的直接子对象（数组的元素 / 结构体的槽）：
 * *coff = 子对象基址偏移，*cat = 子对象类型，*cstart = 子对象首叶子在 adt 内的序号。
 * 没有子对象（标量）时 *cat = NULL。 */
static void agg_child(Type*adt,int off,int pos,int*coff,Type**cat,int*cstart){
    *cat=NULL;
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type*et_t=type_base(adt);
        int es=(int)type_size(et_t); int ec=agg_cap1(et_t);
        if(es<=0) return;
        int i=pos/ec;
        *coff=off+i*es; *cat=et_t; *cstart=i*ec; return;
    }
    {   StructDef*sd=struct_of(adt);
        if(sd){
            if(sd->is_union){ *coff=off+slot_off(sd,0); *cat=slot_adt(sd,0); *cstart=0; return; }
            int b=0;
            for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)){
                Type*sat=slot_adt(sd,mi);
                int c=agg_cap1(sat);
                if(pos<b+c){ *coff=off+slot_off(sd,mi); *cat=sat; *cstart=b; return; }
                b+=c;
            } } }
}
/* 字符串字面量能否整体初始化类型为 adt 的对象：C11 6.7.9p14 的「字符类型数组」——元素本身是 char 系。
 * init_item_whole 的串分支按最内层元素判（`char n[2][3]` 也算），那是「串占满一个槽」的判法；
 * 往里找落点时按一维判：`struct { char n[2][3]; } x = { "ab", "cd" };` 两个串分别落 n[0]、n[1]。 */
static int init_str_fits(Type*adt){
    return adt&&type_kind(adt)==TY_ARRAY&&is_char_t(type_base(adt));
}
/* 聚合体值能否整体落到类型为 cur 的子对象：字符串、数组类型的表达式照 init_item_whole 的判定；
 * 结构体 / 联合体值要求是同一个聚合体定义，否则继续往里找
 * （`struct { int x; struct { P p; int y; } w; } s = { 1, p0 };` 落到 w.p，不落到 w）。 */
static int init_whole_ok(Node*it,Type*cur){
    Type*et=expr_type_adt(it);
    TypeStruct*es=type_struct_info(et), *cs=type_struct_info(cur);
    if(!es) return 1;
    return cs==es;
}
/* 位置决策（不发射；解析期设计器路径的光标推进 cursor_step 与它共用同一份）。
 * 槽（sat，基址 soff）已填 pos 个叶子时，初始化项 it 落到哪里；返回推进后的 pos（≥ agg_cap1(sat) 即本槽填满）。
 * C11 6.7.9p17–20 的「下一个子对象」：
 *   · 标量 → 第 pos 个叶子（叶子项）；
 *   · 子列表 → 从 pos 开始的最大子对象（pos==0 是本槽；否则是恰好从 pos 开始的直接子对象；没有这样的
 *     子对象 = 子对象已填到一半，子列表只是这个叶子的花括号标量初始化式，6.7.9p11）；
 *   · 字符串 → 从 pos 起、顺着「恰好从 pos 开始」的子对象往里找，第一个 char 数组；
 *   · 聚合体值 → 同上，第一个与它同定义的聚合体；
 *   · 往里找不到落点的字符串 / 聚合体值 = 叶子项（`char *p` 成员 ← 字符串）。
 * *tgt / *toff = 目标子对象的类型与偏移，*whole = 1 整体项、0 叶子项（三个指针都可为 NULL）。
 * DEF-INIT-STR-01（2026-12-10）：此前整体项在 pos>0 时一律跳过本槽去填下一个（`struct P a[2] = { 1, "ab",
 * { 2, "c" } }` 把 "ab" 当标量存进 n[0]、把 {2,"c"} 丢给不存在的 a[2]），在 pos==0 时又只认「本槽」不往里找
 * （`struct { char n[3]; } s[2] = { "ab", "cd" }` 把串地址存进 n[0]）。 */
static int init_slot_place(Type*sat,int soff,int pos,Node*it,Type**tgt,int*toff,int*whole){
    Type*cur=sat; int coff=soff, cstart=0, rpos=pos;
    /* 三个出参各自独立判空：调用方有只传 whole 的（union 脱糖），出参的清零不能挂在别的指针上 */
    if(tgt){ *tgt=sat; *toff=soff; }
    if(whole) *whole=0;
    if(it->k==N_INITLIST){
        if(pos>0){
            Type*nt=NULL; int noff=0, ns=0;
            agg_child(sat,soff,pos,&noff,&nt,&ns);
            if(!nt||ns!=pos) return pos+1;
            if(tgt){ *tgt=nt; *toff=noff; }
            if(whole) *whole=1;
            return ns+agg_cap1(nt);
        }
        if(whole) *whole=1;
        return agg_cap1(sat);
    }
    for(;;){
        if(it->k==N_STR?init_str_fits(cur):(init_item_whole(it,cur)&&init_whole_ok(it,cur))){
            if(tgt){ *tgt=cur; *toff=coff; }
            if(whole) *whole=1;
            return cstart+agg_cap1(cur);
        }
        {   Type*nt=NULL; int noff=0, ns=0;
            agg_child(cur,coff,rpos,&noff,&nt,&ns);
            if(!nt||ns!=rpos) break;
            cur=nt; coff=noff; cstart+=ns; rpos=0; }
    }
    return pos+1;
}
/* 发射：按 init_slot_place 的落点追加 ISTEPS，返回推进后的 pos。 */
static int init_slot_item(Type*sat,int soff,int pos,Node*it){
    Type*tgt=sat; int toff=soff, whole=0;
    int np=init_slot_place(sat,soff,pos,it,&tgt,&toff,&whole);
    if(whole){
        if(it->k==N_INITLIST) init_list_expand(tgt,toff,it);
        else istep_add(tgt,toff,it);
    } else {
        int lo=0; Type*ladt=NULL;
        agg_leaf(sat,soff,pos,&lo,&ladt);
        if(it->k==N_INITLIST) init_list_expand(ladt,lo,it);   /* 叶子的花括号标量初始化式 */
        else istep_add(ladt,lo,it);
    }
    return np;
}

/* 展开 {…} → 追加到 ISTEPS；返回本次追加的起始下标。
 * M3-3b B2：只按 Type*（原类型串形参退役）；聚合体经 struct_of 反查布局表，槽的类型取 slot_adt。 */
static int init_list_expand(Type*adt,int off,Node*list){
    int n0;
    StructDef*sd;
    if(!list||list->k!=N_INITLIST||!list->lx) return SYM.NISTEP;
    if(SYM.IEXPAND_DEPTH==0&&SYM.ICONSUME_DEPTH==0) SYM.NISTEP=0;   /* 缓冲只按最大的一棵初始化树计；消费中的
                                                     循环还握着下标区间，此时嵌套展开只能追加 */
    SYM.IEXPAND_DEPTH++; n0=SYM.NISTEP;
    if((sd=struct_of(adt))!=NULL){             /* 结构体：按槽顺序（匿名聚合体整体一槽） */
        int mi=0, pos=0;                        /* mi=当前槽的首成员；pos=当前（聚合体）槽内已填的叶子数 */
        for(int i=0;i<list->lx->nitems;i++){
            Node*it=list->lx->items[i];
            if(it->k==N_INITLIST&&it->numw>0){   /* 成员跳转项（ADR-52 §4.5）：union 列表按列表顺序落到指定成员 */
                int jm=(int)it->numw-1; if(jm>=sd->nm) break;
                init_list_expand(slot_adt(sd,jm), off+slot_off(sd,jm), it);
                continue;
            }
            if(mi>=sd->nm) break;
            Type*sat=slot_adt(sd,mi); int soff=off+slot_off(sd,mi);
            pos=init_slot_item(sat,soff,pos,it);
            if(pos>=agg_cap1(sat)){ mi=slot_next(sd,mi); pos=0; }
        }
    } else if(adt&&type_kind(adt)==TY_ARRAY){   /* 数组：子列表/字符串/聚合体值归位，标量扁平续填 */
        Type*et_t=type_base(adt);
        int es=(int)type_size(et_t);
        int count=es>0?(int)(type_size(adt)/es):0;
        Node**items=list->lx->items; int ni=list->lx->nitems;
        if(is_char_t(et_t)&&ni>0&&items[0]->k==N_STR){
            /* C11 6.7.9p14：char 数组由字符串字面量初始化时花括号可省——`{ "ab" }` 整体落本数组，其后的项
               是多余项。声明最外层的这种写法由 unwrap_char_str 拆开；成员 / 元素位置的 `{ "ab" }`
               （`struct P a[2] = { 1, { "ab" } }`）此前走到下面的元素循环，被当成「首元素 = 串地址」。 */
            istep_add(adt,off,items[0]);
        } else if(count<=0||es<=0){                    /* 尺寸不可知：按最内层元素顺序铺 */
            Type*el_t=et_t;
            while(el_t&&type_kind(el_t)==TY_ARRAY) el_t=type_base(el_t);
            for(int i=0;i<list->lx->nitems;i++) istep_add(el_t, off+i*(int)type_size(el_t), list->lx->items[i]);
        } else {
            int idx=0, pos=0;
            for(int i=0;i<list->lx->nitems&&idx<count;i++){
                pos=init_slot_item(et_t,off+idx*es,pos,list->lx->items[i]);
                if(pos>=agg_cap1(et_t)){ idx++; pos=0; }
            }
        }
    } else {                                    /* 标量：花括号包着单个标量（`{7}`、`{{7}}`） */
        Node*it=scalar_init_item(list);
        if(it&&it->k!=N_INITLIST) istep_add(adt, off, it);
    }
    SYM.IEXPAND_DEPTH--;
    return n0;
}

/* 0.1.16：聚合初始化递归编码（数组/结构体/嵌套花括号）。
 * 字符串地址在本函数调用前已分配（main 中 strings_walk -> gen_glob_data）。 */
/* 标量叶子编码：_Bool 的静态初值归一到 0/1（`_Bool g = 5;` → 1） */
static void enc_scalar(Type*adt,tri_wide v,unsigned char*d,int size){   /* ty 形参随 bool 判定语义化而移除（C2-e1） */
    enc_word((adt&&type_kind(adt)==TY_BOOL)?(v!=0):v,d,size<9?size:9);   /* C2-e1 */
}
/* 字符串字面量作初始化式的约束检查（DEF-DIAG-STRLEAF-01；C11 6.7.9p2、p14）。落位的两条路径——运行期
 * gen_init_at、静态期 init_encode——动手之前都先过这一道，判据只有这一份：
 *   落点是 char 系数组 → 字符数（slen 含结尾 NUL，减 1）不得超过元素数，恰好装下字符时不要 NUL；
 *                        多维数组按第一行算（整个数组 ← 一个串只发生在声明最外层）；
 *   落点是指针         → 合法，存串地址（含指针数组的元素）；
 *   其余               → 不合。此前把串地址静默存进标量（char c = "abc" 得到的是地址的截断值）。
 * 两条路径对超长串本来就是截到容量、不越界，缺的只是诊断。本实现只有报错通道：clang 默认对超长只警告
 * （-pedantic-errors 才是错），这里按后者。没有语义类型的目标不判。返回 1 = 已报诊断，调用方不落位。 */
static int init_str_check(Type*tgt,Node*str){
    char pre[24]; int ln=str->numw>0?(int)str->numw:0;
    pre[0]=0; if(ln) snprintf(pre,sizeof pre,"L%d: ",ln);
    if(tgt&&type_kind(tgt)==TY_ARRAY){
        Type*in=tgt; while(in&&type_kind(in)==TY_ARRAY) in=type_base(in);   /* 最内层元素 */
        if(is_char_t(in)){
            Type*row=type_base(tgt); if(!(row&&type_kind(row)==TY_ARRAY)) row=tgt;
            int es=(int)type_size(in), cap=es>0?(int)(type_size(row)/es):0;
            if(str->slen-1>cap){
                cx_errorf("%serror: initializer-string for char array is too long (%d characters, array of %d)\n",
                          pre,str->slen-1,cap);
                return 1;
            }
            return 0;
        }
        tgt=type_base(tgt);                 /* 非 char 系元素的数组：串作为地址存进一个元素，看元素类型 */
    }
    if(!tgt) return 0;
    if(type_kind(tgt)==TY_PTR) return 0;
    {   char*tn=ty_print(tgt);
        cx_errorf("%serror: initializing '%s' with a string literal\n",pre,tn?tn:"?");
        free(tn); }
    return 1;
}
static int is_char_array_t(Type*t){
    Type*b=t;
    if(!t||type_kind(t)!=TY_ARRAY) return 0;
    while(b&&type_kind(b)==TY_ARRAY) b=type_base(b);
    return b&&is_char_t(b);   /* DEF-INIT-STR-02（2026-12-10）：char 系三种都认。此前只认 plain char，
                                 signed / unsigned char 数组的 "pq" 落到下面按串地址记重定位（link error: 重定位越界；
                                 结构体成员位置则截成 3 个 tryte 的错值）；运行期路径（gen_init_at）一直是按 is_char_t 判的 */
}
/* B4.5-a（DEF-FLOAT-STATIC-INIT-01）：静态初值的浮点常量求值。定义在 TF45 档位常量之后
 * （emit_fneg_raw 之后，与编译期 TF45 助手同处）。init_encode 按叶子目标类型分派到这里：
 *   目标是浮点类型          → s_fval：值 = TF45 raw
 *   初值子树里有浮点字面量  → s_ival：值 = 换算 / 截断后的整数
 * 两者都返回 1 表示 *out 有效；0 表示折叠不了，*why 给原因，调用方负责诊断。 */
static int fnum_in(Node*n);
static int s_fval(Node*n,tri_wide*out,const char**why);
static int s_ival(Node*n,Type*tgt,tri_wide*out,const char**why);
static int type_has_complex(Type*t);
static void init_encode(Type*adt,Node*init,unsigned char*d,int size,
                        int *strinit,int cxinit){   /* C2-e1/B2：只按 Type*（声明处按构造）；cxinit 镜像运行期 P5 豁免 */
    if(!init) return;
    if(init->k==N_INITLIST){
        /* 与运行期同一份展开（部分花括号 / 扁平续填 / 字符串 / 聚合体值）；未列出的叶子
           由 calloc 保证为 0 */
        int n0=init_list_expand(adt,0,init), n=SYM.NISTEP;
        SYM.ICONSUME_DEPTH++;
        for(int i=n0;i<n;i++){
            InitStep st=SYM.ISTEPS[i];
            int sz=st.adt?(int)type_size(st.adt):9;   /* C2-e1；M3-3b B2：串兜底退役，无语义类型按未知尺寸 9 */
            if(st.off>=size) break;
            if(sz<1||st.off+sz>size) sz=size-st.off;
            init_encode(st.adt,st.item,d+st.off,sz,strinit,cxinit);
        }
        SYM.ICONSUME_DEPTH--;
        return;
    }
    if(init->k==N_COMPOUND){
        /* DEF-GLOB-CL-01：复合字面量按值作文件作用域初值（`struct S g=(struct S){1,2};`、
         * `char g=(char){300};`）。C11 6.5.2.5 的匿名对象与目标对象同型，初值就是它自己的
         * 初始化列表——剥掉节点后交给下面同一条静态展开路，不再另造存储。
         * 取址形态 `&(T){...}` 已在 gcl_lower_globals 里换成匿名全局名，不会走到这里。
         * 标准口径：项目目标语言是 STD-TRV-LANG-02 的 C23 目标集，此处按 C23 6.5.2.5
         * （该条自 C99 6.5.2.5 起未变）判；宿主参考列也必须用 -std=c23，不用 c11。 */
        Type *ct=expr_type_adt(init);
        Type *ca=ct?ct:adt;
        init_encode(ca,init->e,d,size,strinit,cxinit||type_has_complex(ca));
        return;
    }
    if(init->k==N_STR){
        if(init_str_check(adt,init)) return;   /* DEF-DIAG-STRLEAF-01：与运行期同一道检查 */
        if(is_char_array_t(adt)){   /* M3-3b B2：语义判定。DEF-INIT-STR-02：判据由只认 plain char 扩到 char 系（见 is_char_array_t） */
            for(int i=0;i<init->slen&&i<size;i++) d[i]=(unsigned char)init->s[i];
        } else {
            enc_word(init->straddr,d,size<9?size:9);
            reloc_add(NULL,init->strsym,0,d);
        }
        return;
    }
    { int bw;
      if(adt&&type_kind(adt)==TY_BITINT){ bw=adt->bit_width;   /* C2-f：语义版（原串解析退役，bs 随之不再读）；_BitInt 全局对象初值存原始位型 */
          tri_wide cv=0; int known=0;
          if(init->k==N_NUM){ cv=init->numw; known=1; }
          else { SVal sv; if(s_static(init,&sv)&&!sv.sym){ cv=sv.v; known=1; } }
          if(!known){
              fprintf(stderr,"UNSUPPORTED: _BitInt 全局初始化 '%s' 必须是整型常量表达式\n",
                      SYM.current_glob_name?SYM.current_glob_name:"?");
              exit(2);
          }
          enc_word(bitint_raw_const(cv,bw),d,size<9?size:9); return;
      } }
    if(!cxinit&&((adt&&type_is_float_t(adt))||fnum_in(init))){   /* B4.5-a：P5 复数载体延用整数载荷，其余目标走 TF45 求值 */
        tri_wide fv; const char*why=NULL; int ff=(adt&&type_is_float_t(adt))?1:0;
        if((ff?s_fval(init,&fv,&why):s_ival(init,adt,&fv,&why))){
            if(ff) enc_word(fv,d,size<9?size:9); else enc_scalar(adt,fv,d,size);
            return;
        }
        cx_errorf("error: 初始化 '%s'（数据偏移 %d tryte）：%s\n",
                  SYM.current_glob_name?SYM.current_glob_name:"?",(int)(d-SYM.RELOC_BASE),why?why:"不是常量表达式");
        return;
    }
    if(init->k==N_NUM){ enc_scalar(adt,init->numw,d,size); return; }
    if(init->k==N_UN&&!strcmp(init->s,"-")&&init->e->k==N_NUM){
        enc_scalar(adt,-init->e->numw,d,size); return;
    }
    if(init->k==N_VAR){ tri_wide cv;
        if(named_const(init->s,&cv)){ enc_scalar(adt,cv,d,size); return; } }
    {   /* 函数地址作初值（M2-3a B4）：f / &f / (T)f / (T)&f。函数地址到汇编结束才最终确定（窥孔优化会前移标签，
           导入单元的代码后拼），所以数据里先写 0、记一条指向函数名的重定位：reloc_resolve(0) 对它延后，
           汇编之后由 reloc_resolve(1) 按标签地址回填。 */
        Node*fv=init;
        while(fv->k==N_CAST) fv=fv->e;
        if((fv->k==N_ADDR||(fv->k==N_UN&&fv->s&&!strcmp(fv->s,"&")))&&fv->e->k==N_VAR) fv=fv->e;
        if(fv->k==N_VAR&&is_known_fn(fv->s)){ enc_scalar(adt,0,d,size); reloc_add(fv->s,-1,0,d); return; }
    }
    if(init->k==N_VAR || (init->k==N_UN&&!strcmp(init->s,"&")&&init->e->k==N_VAR)){
        Node*v = init->k==N_VAR ? init : init->e;
        if(is_known_fn(v->s)) s_fail(v,"函数地址参与算术或复合表达式作数据初值暂不支持（只支持 f / &f / 强转）");
        if(init->k==N_VAR){
            /* 裸全局名只有数组/结构体才是"首地址"常量。标量全局的**值**不是
               常量表达式（`int a=1; int b=a;`，GCC 报 initializer element is
               not constant）——旧路径不查类型，静默编成 b=&a（2026-12-04 根修）。 */
            Global*vg=global_find(v->s);
            int isaddr=0;
            if(vg){                         /* 语义类型取登记处的（C1-2）；取不到（不透明类型名等）才按布局串判 */
                Type *vt=vg->adt;
                if(vt) isaddr=(type_kind(vt)==TY_ARRAY||type_kind(vt)==TY_STRUCT
                               ||type_kind(vt)==TY_UNION);
                else isaddr=(is_array(vg->ty)||struct_of(vg->adt)!=NULL);
            }
            if(!isaddr) s_fail(v,"读取了非常量对象的值");
        }
        /* 逐元素记重定位（与下面常量折叠一支同一做法）。此前只把符号名经 addrsym 交给调用方、在对象的
           首地址补一条：静态指针数组的初始化表里写裸数组名 / 结构体名
           （static char *names[2] = {buf1, buf2};）时只有首元素拿到地址（还是最后那个名字），其余元素是 0。 */
        enc_scalar(adt,0,d,size);
        reloc_add(v->s,-1,0,d);
        return;
    }
    {   SVal sv;                                  /* 常量表达式折叠（s_static） */
        SYM.SVAL_STRSYM=-1;
        if(s_static(init,&sv)){
            tri_wide a=sv.v;
            if(sv.sym) a+=sv.sym->addr;           /* 地址常量：此时地址已分配 */
            enc_scalar(adt,a,d,size);
            if(sv.sym) reloc_add(sv.sym->name,-1,sv.v,d);
            else if(SYM.SVAL_STRSYM>=0) reloc_add(NULL,SYM.SVAL_STRSYM,sv.v-SYM.SVAL_STRADDR,d);
            SYM.SVAL_STRSYM=-1;
            return;
        }
    }
    fprintf(stderr,"UNSUPPORTED: 全局初始化必须是编译期常量（got kind=%d sym=%s）\n",
            init->k,init->s?init->s:"?");
    exit(2);
}
static void global_init_data(Type*adt,Node*init,unsigned char**out_data,
                             int size,int *strinit){
    unsigned char*d=calloc(1,(size_t)size);
    if(!d && size>0){ fprintf(stderr,"out of memory for global data (%s)\n",
                                SYM.current_glob_name?SYM.current_glob_name:"?"); exit(2); }
    SYM.RELOC_CUR=SYM.current_glob_name; SYM.RELOC_BASE=d;   /* init_encode 的重定位按它算偏移 */
    *strinit=0;
    init_encode(adt,init,d,size,strinit,type_has_complex(adt));   /* C2-e1；静态 P5 豁免与运行期同源 */
    *out_data=d;
}
/* 地址分配与数据生成挪到 STRBASE 定义之后（见 "全局变量（续）"）。 */

/* S4：顶层同步——从出错声明的起点数花括号配平，向前跳到它的 ; 或函数体的 }。 */
static void top_resync(int start){
    int d=0;
    for(int i=start;i<LEX.IPOS;i++){
        if(tok_at(i)->s&&!strcmp(tok_at(i)->s,"{")) d++; else if(tok_at(i)->s&&!strcmp(tok_at(i)->s,"}")) d--; }
    while(!atk(TK_EOF)){
        if(at("{")) d++;
        else if(at("}")){
            if(d<=0){
                LEX.IPOS++;
                return;
            }
            d--;
        }
        else if(at(";")&&!d){
            LEX.IPOS++;
            return;
        }
        LEX.IPOS++;
    }
}
/* 形参的数组退化（C11 6.7.6.3p7）：说明符类型套上声明符维度之后要是数组，首维退化为指针、内层维度保留——
 * int a[5] → int*，int m[][3] → int[3]*。返回退化后的布局串；运行期维度（VLA）照旧记进 VMT。
 * 布局串按构造给出：声明符维度套在说明符类型的外层（dims_fold），整个类型是数组就取「指向首元素的指针」。
 * 数组别名再带维度时这一点才是关键——typedef int G[2][3]; int f(G x[2]) 的 x 是「2 个 G」退化的指针，
 * 即 int[2][3]*；按布局串拆分会把说明符自带的维度排到前面，得到 int[3][2]*。
 * 说明符自带的维度（抽象数组形参 int f(int[3])）只在说明符类型真是数组时才拆出来记下：别名是指向数组的
 * 指针（typedef int (*PA)[2][3]; int f(PA p)）时串是 int[2][3]*，它已经是指针，拆了会把行指针削成 int[3]*。
 * *psem：形参的语义类型，按构造给出——说明符类型套上声明符维度（运行期维度记成 VLA），整个类型是数组
 * 就取「指向首元素的指针」，否则就是说明符类型（星号已被 parse_type_adt 吸收在内）。
 * 单维数组形参因此 = 指向说明符类型的指针，对函数指针别名元素（typedef int (*F)(int); int f(F t[2])）保住签名。
 * 布局串仍从布局类型打印（pldt 套上声明符维度）：函数指针别名打印成 int*，上例的串是 int**；
 * 从语义类型打印会得到 ?**（函数类型在串里没有写法）。
 * 数组别名带运行期维度（typedef int G[2][3]; int f(int n, G m[n])）：m 是指向 G 的指针，布局串 int[2][3]*；
 * 内维也是运行期时（G m[n][k]）VMT 的元素大小取说明符类型的大小（此前按削掉维度的串取，别名全丢）。 */
static char *param_array_decay(Node *f, char *pt, Type *padt, Type *pldt, Type **psem){
    char dims[128]="";
    char *pbase=strdup(pt);
    int vrt=0, nsl=0;
    int srt[VMT_MAXD];                  /* 声明符维度是运行期的 */
    Node *vd[VMT_MAXD]; long long vs[VMT_MAXD]; long long sl[VMT_MAXD]; int vn=0;
    int pelem=padt?(int)type_size(padt):9;   /* 说明符类型的大小：VMT 最内层元素 */
    if(pelem<=0) pelem=9;
    if(!padt||type_kind(padt)==TY_ARRAY){ char*br0=strchr(pbase,'[');
        if(br0){ snprintf(dims,sizeof(dims),"%s",br0); *br0=0; } }
    while(accept("[")){                   /* [static N] / [const N]：限定词与 static 对退化后的指针无语义 */
        decl_array_quals(); char cnt[32]="";
        Node *dd=NULL; long long sc=-1; int rt=0;
        if(!at("]")){
            if(cur()->kind==TK_NUM){
                sc=(long long)cur()->numw; array_dim_text(cnt,sizeof(cnt));
            } else { dd=parse_expr(); rt=1; snprintf(cnt,sizeof(cnt),"0"); sc=-1; }
        }
        expect("]");
        if(nsl<VMT_MAXD){ sl[nsl]=sc; srt[nsl]=rt; nsl++; }   /* 声明符维度（书写顺序；空维 -1） */
        if(nsl>=2){                       /* 声明符的首维退化为指针，只保留它的内层维度 */
            if(vn>=VMT_MAXD){ fprintf(stderr,"UNSUPPORTED: too many VLA dimensions\n"); exit(2); }
            vd[vn]=dd; vs[vn]=sc; vn++;
            if(rt) vrt=1;
        }
        char tmp[160]; snprintf(tmp,sizeof(tmp),"[%s]",cnt);
        strncat(dims,tmp,sizeof(dims)-strlen(dims)-1);
    }
    if(padt&&nsl<VMT_MAXD){             /* 语义类型：说明符类型套上声明符维度（外维在前） */
        Type *L=padt; int i;
        for(i=nsl-1;L&&i>=0;i--) L=type_array(CX.types,L,srt[i]?-1:sl[i],srt[i]?1:0);
        if(L&&type_kind(L)==TY_ARRAY) *psem=type_ptr(CX.types,type_base(L),0);
    }
    if(vrt){
        vmt_add_multi(f,f->fx->nparams,vn,pelem,vd,vs);
        char pbuf[256]; snprintf(pbuf,sizeof(pbuf),"%s*",pbase); pt=strdup(pbuf);
    } else if(dims[0]){
        int by_adt=0;
        if(padt&&pldt){                   /* 布局串从布局类型打印：与语义类型只差函数类型的写法 */
            Type *L=dims_fold(pldt,sl,nsl);
            if(L&&type_kind(L)==TY_ARRAY){
                char *ps=ty_print(type_ptr(CX.types,type_base(L),0));
                if(ps){ pt=ps; by_adt=1; }
            }
        }
        if(!by_adt){
            /* 去掉第一维（它退化为指针），其余维度保留 */
            char*first_end=strchr(dims,']');
            char rest[128]=""; if(first_end&&first_end[1]) snprintf(rest,sizeof(rest),"%s",first_end+1);
            char buf[256]; snprintf(buf,sizeof(buf),"%s%s*",pbase,rest);   /* pbase：抽象形态下 pt 自带 [..] */
            pt=strdup(buf);
        }
    }
    if(!*psem) *psem=padt;               /* 没有数组后缀：语义类型就是说明符类型 */
    free(pbase);
    return pt;
}
static void hoist_static_walk(Node*n,const char*fn);   /* M3-04-β：函数体解析完立即 hoist */
static void strings_collect(Node*n);                  /* M3-04-β：函数体字符串 occurrence */
static int defer_scan(Node*fbody,NodeFuncExt*fx);     /* M3-04-γ：deferred 预扫 */
static void fnret_add(Node*f);                        /* M3-04-δ：FNRETS 增量 */
static void lower_function_now(int fnsidx);    /* M3-04-δ：parse 期函数级下降（RFC-M4-04 去 Node* 形参） */
static int ast_depth_ok(Node *root);                 /* AST 深度单函数检查（定义在后） */
static void ast_release(Node *n,int keep);            /* AST 释放（定义在后） */
static void ast_release_flush(void);
/* M3-04-3a-2（堆门禁根修，证据：峰值 20,550,870 > 本批前 18,964,458，Δ+1,586,412）：
 * 函数体 Arena 的块容量不能取 ARENA_DEFAULT_CHUNK（4320 字 = guest 38,880 / host
 * 34,560 字节）。deferred 函数的 Arena 按归属模型活到最终 lower，64 个默认块在解析
 * 完成点（= 堆峰值点）常驻约 2.49M tryte，盖过按函数回收 EXT 的收益。函数体负载
 * 本身很小（设计探针：80,925 个节点共 520,808 字节，885 个函数均值约 0.6KB），
 * 块取默认块的 1/32（135 字：guest 1,215 tryte / host 1,088 字节对齐后）：常规函数
 * 一块够用，大函数由 Arena 追加下一块（guest 每块块头/对齐开销约 54 tryte）。deferred
 * 的 64 个 Arena 在峰值点因此只占约 80K tryte，而不是 2.49M。 */
#define FN_EXT_CHUNK ((size_t)135 * sizeof(void *))
/* —— DEF-DECL-MIX-01（2026-12-11）：同一声明里混写函数声明符 ——
 * C11 6.7 允许一条声明里既有对象声明符又有函数声明符：`struct S *p, f(void);` 声明对象 p
 * 与函数 f（f 的返回类型是**说明符类型** struct S，不是 struct S*——星号只属于 p）。
 * 此前顶层在 ',' 之后只认对象声明符（把 f 收成全局变量，紧接着在 '(' 上报
 * `expect ';' got '('`）；块作用域则整条声明无条 return，把已解析的对象静默丢掉
 * （`int a, f(void);` 之后用 a 报 undeclared）——明拒还能看见，静默丢声明更坏。
 * 定位（用户 2026-12-11 裁决）：**按 PARTIAL 处理**——合法形态一律正确编译、绝不新增 REJECT；
 * 块作用域的原型不登记（与既有单条块内原型同口径），计入 declmix 而不是报错。 */
/* ',' 之后的声明符是不是函数声明符：[星号与限定词序列] 标识符 '('。
 * `(*f)(void)` 不在此列——那是函数指针**对象**，at_complex_declarator() 已经接住。 */
static int top_fn_decl_ahead(void){
    int i=LEX.IPOS;
    for(;;){
        const char *s=tok_s(i);
        if(s&&!strcmp(s,"*")){ i++; continue; }
        if(s&&(!strcmp(s,"const")||!strcmp(s,"volatile")||!strcmp(s,"restrict"))){ i++; continue; }
        break;
    }
    return tok_kind(i)==TK_ID && tok_s(i+1) && !strcmp(tok_s(i+1),"(");
}
/* 顶层声明的容器：四条平行数组（64 槽预分配；收尾 decl_fit 收缩）。
 * 混写函数声明符时要把已收集的对象**提前提交**，提交后容器必须重建——否则后续声明符
 * 会写进已经 free 的数组（这正是「先提交再继续」最容易踩的坑）。 */
static void decl_container_init(Node *decl){
    decl->dx->dnames    =malloc(sizeof(char*)*64);
    decl->dx->dtypes    =malloc(sizeof(char*)*64);
    decl->dx->dinit     =malloc(sizeof(Node*)*64);
    decl->dx->dtypes_adt=malloc(sizeof(Type*)*64);
    decl->dx->ndecls=0;
}
static void decl_container_free(Node *decl){
    free(decl->dx->dnames); free(decl->dx->dtypes);
    free(decl->dx->dinit);  free(decl->dx->dtypes_adt);
    decl->dx->dnames=NULL; decl->dx->dtypes=NULL;
    decl->dx->dinit=NULL;  decl->dx->dtypes_adt=NULL;
    decl->dx->ndecls=0;
}
/* 原型登记（两条路共用）：① 常规原型路径——形参表已逐个解析出 ptypes / ptypes_adt；
 * ② 同一声明里混写的函数声明符——形参类型直接取自声明符文法给出的函数类型。
 * 去重按名字（重复原型只登记一次）；`static` 跟在非 static 原型 / 定义之后仍报错。
 * 形参类型数组归本表持有，活到进程结束（与常规路径同口径）。 */
static void proto_register(const char *name,const char *ret,Type *ret_adt,
                           int variadic,int nparams,char **ptypes,Type **ptypes_adt,int is_static)
{
    int k2, seen=0;
    for(k2=0;k2<SYM.NPROT;k2++) if(!strcmp(SYM.PROTOS[k2],name)){seen=1;break;}
    if(!seen){
        SYM.PROTOS=grow(SYM.PROTOS,&SYM.CAPPROT,SYM.NPROT,sizeof(char*));
        if(SYM.NPROT>=SYM.CAPPRET){SYM.CAPPRET=SYM.CAPPRET?SYM.CAPPRET*2:16;
            SYM.PROTRETS=realloc(SYM.PROTRETS,sizeof(char*)*SYM.CAPPRET);
            SYM.PROTVAR=realloc(SYM.PROTVAR,sizeof(int)*SYM.CAPPRET);
            SYM.PROTNP=realloc(SYM.PROTNP,sizeof(int)*SYM.CAPPRET);
            SYM.PROTSTATIC=realloc(SYM.PROTSTATIC,sizeof(int)*SYM.CAPPRET);
            SYM.PROTPT=realloc(SYM.PROTPT,sizeof(char**)*SYM.CAPPRET);
            SYM.PROTPT_ADT=realloc(SYM.PROTPT_ADT,sizeof(Type**)*SYM.CAPPRET);
            SYM.PROTRET_ADT=realloc(SYM.PROTRET_ADT,sizeof(Type*)*SYM.CAPPRET);}
        SYM.PROTOS[SYM.NPROT]=strdup(name);
        SYM.PROTRETS[SYM.NPROT]=strdup(ret?ret:"int");
        SYM.PROTRET_ADT[SYM.NPROT]=ret_adt;
        SYM.PROTVAR[SYM.NPROT]=variadic;
        SYM.PROTNP[SYM.NPROT]=nparams;
        SYM.PROTSTATIC[SYM.NPROT]=0;
        SYM.PROTPT[SYM.NPROT]=ptypes;
        SYM.PROTPT_ADT[SYM.NPROT]=ptypes_adt;
        k2=SYM.NPROT; SYM.NPROT++;
    }
    if(is_static){                     /* 此前有过非 static 的原型或定义 = 混用链接，报错 */
        if((seen&&!SYM.PROTSTATIC[k2])||fn_defined_external(name)){
            cx_errorf("error: static declaration of '%s' follows non-static declaration\n",name);
        }
        SYM.PROTSTATIC[k2]=1;               /* 只增不减：`extern` 原型不改已确定的链接 */
    }
}
/* 从函数类型登记原型：形参类型串由 ADT 打印（形参名对代码生成无意义，PROTPT 只存类型）。
 * noar=1（`f()` 无原型信息）时形参个数记 -1、两张形参类型表为 NULL——与常规路径同口径。 */
static void proto_register_ftype(const char *name,Type *fty,const char *ret_sp,int is_static,int noar)
{
    int np=noar?0:type_nparams(fty), i;
    char **pt=NULL; Type **padt=NULL;
    if(np>0){
        pt=malloc(sizeof(char*)*(size_t)np);
        padt=malloc(sizeof(Type*)*(size_t)np);
        if(!pt||!padt){ fprintf(stderr,"trirv_cc: out of memory（混写声明的原型形参表）\n"); exit(125); }
        for(i=0;i<np;i++){
            Type *q=type_param(fty,i);
            char *s=ty_print(q);               /* 经 ty_print 驻点：bridge 棘轮必须保持 0 */
            pt[i]=s?s:strdup("int");
            padt[i]=q;
        }
    }
    proto_register(name,ret_sp,type_ret(fty),type_variadic(fty),noar?-1:np,pt,padt,is_static);
}
/* 提交一条对象声明（声明符全部解析完、记号已在 ';'）：完整性检查、空首维回填、登记全局表、
 * 对齐与 constexpr、浮点语义。抽成函数是为了让「同一声明里混写函数声明符」能在中途提交
 * （`struct S *p, f(void);` 的 p 必须在 f 的原型登记之前落地）。 */
static void top_obj_commit(Node *decl,int decl_ln,int galign,int gconstexpr,int top_vol){
    for(int i=0;i<decl->dx->ndecls;i++){
        char*gty=decl->dx->dtypes[i];
        Type*gadt=decl->dx->dtypes_adt?decl->dx->dtypes_adt[i]:NULL;   /* C2-b：语义 kind 与 gty 同源 */
        { Type *ibad=incomplete_agg(gadt);          /* 对象类型必须完整（C11 6.7p7）；按语义类型判 */
          if(ibad){
            char *ib=ty_print(ibad);
            cx_errorf("L%d: error: variable '%s' has incomplete type '%s'\n",
                    cur()->line,decl->dx->dnames[i],ib?ib:"?"); free(ib);
          } }
        int gfill=0;                              /* 回填后的首维元素数（0 = 没有回填） */
        if(gadt&&type_kind(gadt)==TY_ARRAY){
            /* 未显式给维度且初始化为字符串/列表的：C 语义由初始化推断。
               我们的 dim_text 对空维度记 "0" —— 这里按初始化补齐。 */
            int cnt=(int)type_array_len(gadt); if(cnt<0) cnt=0;   /* M3-3b B3-b：语义首维（空维度记 -1 → 0） */
            Node*init=decl->dx->dinit[i];
            if(cnt==0&&init){
                if(init->k==N_STR) cnt=init->slen;   /* slen 含结尾 NUL；此前多算一个元素（M2-3a B3） */
                else if(init->k==N_INITLIST) cnt=init->lx->nitems;
            }
            if(cnt<=0){ fprintf(stderr,"UNSUPPORTED: 全局数组需要显式维度\n"); exit(2); }
            /* 0.1.16 勘误：空维度是**第一维**——必须就地替换 [0]，
               不能把 [n] 追加到末维（BINLV[][5] → 曾变 char*[5][10]，元素跨距/下标全错）。 */
            { char tmp[256]; snprintf(tmp,sizeof(tmp),"%s",gty);
              char *br=strchr(tmp,'['), *cl=br?strchr(br,']'):NULL;
              char buf[320];
              if(br&&cl){ *br=0; snprintf(buf,sizeof(buf),"%s[%d]%s",tmp,cnt,cl+1); }
              else snprintf(buf,sizeof(buf),"%s[%d]",gty,cnt);
              gty=strdup(buf); }
            gfill=cnt;
        }
        {   Type *gcdt=decl->dx->dtypes_adt[i];
            if(gcdt&&type_kind(gcdt)==TY_ARRAY&&type_array_len(gcdt)<0&&gfill>0)
                gcdt=type_array(CX.types,type_base(gcdt),gfill,0);   /* 空首维：按初始化式回填 */
            Global*gg=global_add(decl->dx->dnames[i],gty,0,decl->dx->dinit[i],gcdt);
            if(top_vol&&gg->adt) gg->adt=type_apply_volatile(gg->adt);
            if(galign){ (void)align_effective(decl->dx->dnames[i],galign,ty_align_of(gg->adt),0); gg->align=galign; }
            if(gconstexpr){
                tri_wide cv=0;
                if(!decl->dx->dinit[i]){
                    cx_errorf("error: constexpr variable '%s' requires an initializer\n",decl->dx->dnames[i]); decl->dx->dinit[i]=nnew(N_ERR);
                }
                if(decl->dx->dinit[i]->k!=N_STR&&decl->dx->dinit[i]->k!=N_INITLIST){
                    if(!const_eval(decl->dx->dinit[i],&cv)){
                        cx_errorf("error: constexpr variable '%s' must be initialized by a"
                                " constant expression\n",decl->dx->dnames[i]);
                    }
                    cexpr_add(decl->dx->dnames[i],cv);   /* 文件作用域条目：之后任何 sym_open/close 的基线都含它，不回收 */
                }
            }
            gg->weak = is_weakg(decl->dx->dnames[i]);
            if(getenv("TRV_ASM_DEBUG")&&gg->weak) fprintf(stderr,"[weakg] parse 标记 %s\n",decl->dx->dnames[i]); }
        if(LEX.FLOAT_SEEN&&!CX.err_bad) fsem_init(decl->dx->dinit[i],
            decl->dx->dtypes_adt?decl->dx->dtypes_adt[i]:NULL,decl_ln);   /* TRV-TEMP-FLOAT-GUARD：全局初值；出过错的声明不走查 */
    }
    decl_container_free(decl);
}
static void parse_program(void){
    int TOP_VOLATILE = 0;   /* 原文件级 static，仅本函数先写后读：下放为局部（M2-2/S3）*/
    int PARAM_VOL = 0;   /* 原文件级 static，仅本函数先写后读：下放为局部（M2-2/S3）*/
    int top_start=0;
    while(!atk(TK_EOF)){
        if(CX.err_bad){                      /* S4：上一个顶层声明出过错——没在 ; 或 } 上收尾才同步到声明边界 */
            Token*pv=LEX.IPOS>top_start?tok_at(LEX.IPOS-1):NULL;
            if(top_start==LEX.IPOS||!(pv->s&&(!strcmp(pv->s,";")||!strcmp(pv->s,"}")))) top_resync(top_start);
            CX.err_bad=0;
            if(atk(TK_EOF)) break;         /* 同步恰落在文件尾：不再多走一轮 */
        }
        top_start=LEX.IPOS;
        tok_release();                           /* 1b-1-release：上一顶层声明已消费的段可回收 */
        if(getenv("TRV_TOP")) fprintf(stderr,"[top] '%s' kind=%d\n",cur()->s,cur()->kind);
        skip_attr();                         /* [[noreturn]] void f(…) / [[deprecated]] int x; */
        if(at("_Static_assert")||at("static_assert")){ int ln=cur()->line; take(); parse_static_assert(ln); continue; }
        if(at("typedef")){
            take();
            if(getenv("TRV_TOP")) fprintf(stderr,"[typedef] cur='%s' IPOS=%d\n",cur()->s,LEX.IPOS);
            /* 声明符文法（M2-3a B1，与块作用域同一套）：函数指针 typedef int (*F)(int);、函数类型
             * typedef int F(int);（别名登记 TY_FUNC）、数组别名 typedef int A[3];、指针别名、
             * 多声明符 typedef int *P, A[2], (*FP)(void);。布局类型串与旧口径相同（函数指针 "int*"），
             * 语义类型带签名——此前形如 ( * 名 ) 的只记 "int*"、签名解析完就丢。 */
            Type *tdadt=NULL, *tdldt=NULL;   /* 说明符的语义类型 / 布局类型 */
            int td_nstars=0;
            char tdbase[256];             /* 吸收星号之前的说明符串：其余声明符的基类型 */
            char *tdreal=parse_type_adt(&tdadt,&tdldt,&td_nstars,tdbase);
            Type *tdbase_adt=type_peel_ptr(tdadt,td_nstars);
            Type *tdbase_ldt=type_peel_ptr(tdldt,td_nstars);
            int tdfirst=1;
            for(;;){
                DclInfo tddi;
                Type *db=tdfirst?tdadt:tdbase_adt, *db_l=tdfirst?tdldt:tdbase_ldt;
                /* 出错即离开：错误已报，记号停在出错处，交给 parse_program 循环头同步到声明边界 */
                if(!decl_parse_dcl(db,db_l,0,0,&tddi)) break;
                if(!strcmp(tdfirst?tdreal:tdbase,"auto")){
                    cx_errorf("L%d: error: 'auto' cannot be used in a typedef\n",cur()->line);
                }
                if(!accept(",")){
                    expect(";");
                    { SymEnt*e=sym_put(tddi.name,SK_TYPEDEF);   /* B7-d：文件级别名（stamp −1，永不截断） */
                      e->adt=tddi.fty?tddi.fty:tddi.type; e->ladt=tddi.ltype; }
                    break;
                }
                { SymEnt*e=sym_put(tddi.name,SK_TYPEDEF);
                  e->adt=tddi.fty?tddi.fty:tddi.type; e->ladt=tddi.ltype; }
                tdfirst=0;
            }
            if(getenv("TRV_TOP")) fprintf(stderr,"[alias] real='%s' nm='%s'\n",tdreal,cur()->s);
            continue;
        }
        /* DEF-TOPDECL-01（2026-12-09）：这里原有 enum 与 struct/union 两个特判分支，把关键字开头的
         * 定义当纯类型声明吃掉后 continue，定义后带声明符的写法（`struct S { int a; } s;`、
         * `enum E { A } e;`、`enum E e;`）于是报 "expect ';'"。带 static 等前缀的同一写法走下面的
         * 通用声明路径一直正常，说明 parse_type 本就支持这些形态——特判删除，统一走通用路径；
         * 纯类型声明由下面「at(";") && LAST_TYPE_TAGGED」一支收尾。 */
        Type *ret_adt=NULL;                    /* 说明符的语义类型（M2-3a B1） */
        Type *ret_ldt=NULL;                    /* 说明符的布局类型（M2-3b C1） */
        int ret_nstars=0;                      /* 类型名之后吸收的星号个数（首声明符的 '*' 已并入 ret） */
        char ret_spec_base[256];              /* 吸收星号之前的说明符串：其余声明符的基类型 */
        char*ret=parse_type_adt(&ret_adt,&ret_ldt,&ret_nstars,ret_spec_base);
        Type *ret_spec_adt=ret_adt;            /* 说明符的语义类型留一份：括号声明符会把 ret / ret_adt 换成
                                                 首声明符的类型 */
        int fn_static=SYM.LAST_TYPE_STATIC;     /* 函数定义带 static：TRVO 导出时不进全局命名空间 */
        TOP_VOLATILE=SYM.LAST_TYPE_VOLATILE;
        /* C11 _Alignas（2026-12-05）：文件作用域对象的原始请求值；降对齐在此即报
         * （生效对齐到 assign_glob_addrs 统一算）。函数声明带 _Alignas 无对象语义，忽略。 */
        int galign=SYM.LAST_TYPE_ALIGN;
        int gconstexpr=SYM.LAST_TYPE_CONSTEXPR;   /* C23 constexpr（文件作用域对象） */
        if(is_auto_t(ret_adt)){
            cx_errorf("L%d: error: 'auto' is not allowed at file scope (C23 6.9.2p1)\n",cur()->line);
        }
        if(at(";")&&SYM.LAST_TYPE_TAGGED&&!ty_has_ptr(ret_adt)&&!(ret_adt&&type_kind(ret_adt)==TY_ARRAY)){   /* M3-3b B4-a：语义判定 */
            /* 纯类型声明（无声明符）：struct S; / union U;——此前落进对象声明路径，
             * 把下一行当声明符报 "expect ';' got …"（改动前基准即如此）。 */
            take(); continue;
        }
        skip_attr();
        /* 括号声明符（M2-3a B1）：int (*gp)(void); / int (*gp)(void) = 0; / int (*tab[2])(int), (*p)(void);
         * F *fp;（F 是函数类型别名）——声明符文法 decl_parse_dcl，语义类型带签名（此前字面匹配 ( * 名 )、
         * 跳过参数表、一律记 "int*"）。两种写法是函数定义：
         *   int (*f)(形参表) { … }      —— 名字外的括号只是写法：f 就是返回 ret 的函数，形参表走常规路径；
         *   int (*f(形参表)) { … }      —— f 返回 ret*（*f(…) 的类型是 ret）。两种写法的形参都由常规路径登记。 */
        int gvia=0;                             /* 1 = 首声明符已由文法解析完：gname_gram / ret 已是它的 */
        int fn_lp_end=-1, dcl_end=0;          /* 括号写法的函数：形参表解析完后记号跳到 dcl_end */
        char *gname_gram=NULL;
        Type *gobj_adt=NULL;                   /* 首声明符的语义类型（空 = 登记时按布局串取） */
        if(at("(")&&tok_s(LEX.IPOS+1)&&!strcmp(tok_s(LEX.IPOS+1),"*")
           &&tok_kind(LEX.IPOS+2)==TK_ID&&tok_s(LEX.IPOS+3)&&!strcmp(tok_s(LEX.IPOS+3),")")
           &&tok_s(LEX.IPOS+4)&&!strcmp(tok_s(LEX.IPOS+4),"(")&&params_then_body(LEX.IPOS+4)){
            /* int (*f)(形参表) { 函数体 }：名字外的括号只是写法，f 就是返回类型为 ret 的函数。
               形参表交给下面的常规路径登记——此前整个声明符靠字面匹配，参数表被跳过、f 成了无形参函数
               （函数体用到形参即报未声明）。__libc_start_main 即此形态。 */
            take(); expect("*");
            gname_gram=take_name(cur()->line);
            expect(")");
            gvia=1;
        } else if(at_complex_declarator()||(ret_adt&&type_kind(ret_adt)==TY_FUNC&&!fn_alias_direct())){
            DclInfo gdi;
            if(!decl_parse_dcl(ret_adt,ret_ldt,0,0,&gdi)) continue;   /* 已报错：循环头同步到声明边界 */
            if(gdi.fty){
                /* 声明的是函数（int (*six(void)) {…} 按 C 是「返回 int* 的函数」——*six(void) 是 int，
                 * 此前一律当成返回 int）。返回类型取折叠后的串；形参表交回下面的常规路径登记：
                 * 记号退回到它自己的形参表（文法记下了位置），常规路径解析完形参再跳到声明符末尾。 */
                gname_gram=(char*)gdi.name;
                ret=gdi.lty;
                ret_adt=gdi.fty?type_ret(gdi.fty):ret_adt;   /* 返回类型的语义类型：返回函数指针时带签名 */
                fn_lp_end=gdi.fn_lp_end; dcl_end=gdi.end;
                LEX.IPOS=gdi.fn_lp;
                gvia=1;
            }
            gname_gram=(char*)gdi.name; ret=gdi.lty;
            gobj_adt=gdi.type;                  /* 空首维的回填在收尾处（只换最外层的长度） */
            gvia=1;
        }
        char*name=gvia?gname_gram:take_name(cur()->line);
        skip_attr();
        /* 全局声明：type name ; / type name = init ; / type name[N] ... ;
         * type name, name2 ;   （函数则下一个 token 是 "("） */
        if(!at("(")){
            /* 顶层声明：首个名字已在上面 take()。此处处理它的维度/初始化，
             * 以及后续 `, name` 声明（每个名字可带自己的维度）。 */
            char*base_ty=strdup(ret);
            char gbase[256]; memcpy(gbase,ret_spec_base,sizeof(gbase));
            int gfirst=1, gpend=0;
            int decl_ln=cur()->line;         /* 声明首行（全局初值的语义诊断用） */
            /* 栈上的临时声明容器（k 为 0 即 N_NUM，只借 dx 的平行数组用）：负载也在栈上 */
            NodeDeclExt dext={0}; Node dmy={0}; Node*decl=&dmy; decl->dx=&dext;
            decl_container_init(decl);
            char*gn=name;                       /* 首个名字（已在 746 行取过） */
            /* 括号声明符（M2-3a B1）：首声明符若已由文法解析完，语义类型在 gobj_adt；',' 之后再遇括号声明符
             * （int a, (*fp)(void);）同样走文法。gadt_cur / gty_gram 在循环里从 ',' 分支传到下一轮。 */
            Type *gbase_adt=type_peel_ptr(ret_spec_adt,ret_nstars);   /* 其余声明符的基类型（语义） */
            Type *gbase_ldt=type_peel_ptr(ret_ldt,ret_nstars);       /* 对应的布局类型 */
            Type *gadt_cur=gvia?gobj_adt:ret_adt;    /* 首声明符的语义类型（空 = 给不出） */
            char *gty_gram=NULL;
            int gstars=ret_nstars;               /* 当前声明符在类型名之后吸收的星号数 */
            for(;;){
                char*gty;
                int gnd=0;                       /* 当前声明符的维度数 */
                Dims gd; dims_init(&gd);         /* 当前声明符的维度（书写顺序） */
                Type *glt=NULL;                 /* 说明符类型自身是数组时的布局基类型（维度按构造叠加） */
                if(gfirst){ gty=base_ty; glt=dcl_arr_base(ret_ldt,0); gfirst=0; }
                else if(gty_gram){ gty=gty_gram; gty_gram=NULL; }
                else {
                    gty=strdup(gbase); gstars=gpend;
                    for(int k=0;k<gpend;k++){ char b2[256]; snprintf(b2,sizeof(b2),"%s*",gty); gty=strdup(b2); }
                    glt=dcl_arr_base(gbase_ldt,gpend);
                    gadt_cur=gbase_adt;         /* 其余声明符：说明符的基类型套上自带的星号 */
                    for(int k=0;k<gpend&&gadt_cur;k++) gadt_cur=type_ptr(CX.types,gadt_cur,0);
                }
                for(;;){
                    if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }  /* [[attr]] */
                    if(!at("[")) break;
                    take(); gnd++; char cnt[32]="";
                    if(!at("]")) array_dim_text(cnt,sizeof(cnt));   /* 空维度 [] */
                    expect("]");
                    dims_push(&gd,*cnt?(long long)atoi(cnt):-1);
                    char buf[256]; snprintf(buf,sizeof(buf),"%s[%s]",gty,cnt);
                    gty=strdup(buf);
                }
                /* 说明符类型是数组别名（typedef int G[2][3]; G x[2];）：x 是 2 个 G，int[2][2][3] */
                if(glt&&gd.n){ char *ps=dims_print(glt,gd.v,gd.n); if(ps) gty=ps; }
                /* 语义类型按构造给出（M2-3b C1-2）：说明符类型套上声明符的维度，不再从布局串反推 */
                if(gadt_cur&&gd.n) gadt_cur=dims_fold(gadt_cur,gd.v,gd.n);
                dims_free(&gd);
                Node*init=NULL;
                if(accept("=")){ SYM.INIT_TY_ADT=gadt_cur; init=parse_initval(); SYM.INIT_TY_ADT=NULL; }   /* C2-e2：gadt_cur = 维度折叠后的语义类型 */
                if(init) init=unwrap_char_str(init,gadt_cur?type_is_char_array(gadt_cur)   /* static char g[] = {"abc"} */
                     :spec_is_char_array(decl->dx->ndecls==0?ret_spec_adt:gbase_adt,gstars,gnd));
                ptr_init_check(gadt_cur,init,decl_ln);
                decl->dx->dnames[decl->dx->ndecls]=gn;
                decl->dx->dtypes[decl->dx->ndecls]=gty;
                decl->dx->dinit [decl->dx->ndecls]=init;
                decl->dx->dtypes_adt[decl->dx->ndecls]=gadt_cur;
                decl->dx->ndecls++;
                if(!accept(",")) break;
                /* DEF-DECL-MIX-01：逗号之后可能是**函数声明符**（T *p, f(void), g(int);）。
                   它们不是对象，登记进原型表即可；已收集的对象声明符要先提交（C 里同一声明的
                   每个声明符各自独立：p 是对象、f 是函数，f 的返回类型取说明符基类型，不含 p 的 '*'）。
                   只登记、绝不因「混写」报错——这是「按 PARTIAL 处理」的落点。 */
                {
                    int gfn_end=0;
                    while(top_fn_decl_ahead()){
                        DclInfo gdi2;
                        int gnoar;
                        if(!decl_parse_dcl(gbase_adt,gbase_ldt,0,0,&gdi2)){ gfn_end=1; break; }
                        if(!gdi2.fty) break;                 /* ahead 已判「名字 (」；空签名交回下面的常规路径 */
                        if(decl->dx->ndecls>0) top_obj_commit(decl,decl_ln,galign,gconstexpr,TOP_VOLATILE);
                        if(tok_s(gdi2.fn_lp_end)&&!strcmp(tok_s(gdi2.fn_lp_end),"{")){
                            /* 带函数体的形态（`int *p, f(void){ … }`）：这不是原型，是**函数定义**——
                               交回顶层常规路径（形参表 / 函数体 / hoist / 下降都在那里）。
                               返回类型取声明符折叠出的 fty：`*f(void)` 是「返回 int* 的函数」，
                               不能用说明符基类型。记号回退到它自己的形参表。 */
                            char *grt=ty_print(type_ret(gdi2.fty));
                            ret=grt?grt:strdup("int");
                            ret_adt=type_ret(gdi2.fty);
                            name=(char*)gdi2.name;
                            LEX.IPOS=gdi2.fn_lp;
                            goto top_fn_begin;
                        }
                        { const char *gfr=ty_print(type_ret(gdi2.fty));
                          gnoar=(gdi2.fn_lp>0&&tok_s(gdi2.fn_lp+1)&&!strcmp(tok_s(gdi2.fn_lp+1),")"));
                          proto_register_ftype(gdi2.name,gdi2.fty,gfr,fn_static,gnoar);
                          free((char*)gfr); }
                        decl_container_init(decl);           /* 提交后容器已释放：重建，后续声明符还要往里写 */
                        if(!accept(",")){ gfn_end=1; break; }
                    }
                    if(gfn_end) break;
                }
                if(at_complex_declarator()||(gbase_adt&&type_kind(gbase_adt)==TY_FUNC&&!fn_alias_direct())){
                    DclInfo gdi2;
                    if(!decl_parse_dcl(gbase_adt,gbase_ldt,0,0,&gdi2)) break;  /* 已报错：停在原地，由 expect(";") 收尾 */
                    if(gdi2.fty){
                        cx_errorf("L%d: error: function '%s' has no parameter list written after its name\n",
                                  cur()->line,gdi2.name?gdi2.name:"?");
                        break;
                    }
                    gty_gram=gdi2.lty; gn=(char*)gdi2.name;
                    gadt_cur=gdi2.type;           /* 空首维的回填在收尾处（只换最外层的长度） */
                } else {
                    gpend=0; while(accept("*")) gpend++;
                    while(accept_qual()){ }               /* int a, * restrict b; */
                    gn=take_name(cur()->line);                   /* 下一声明的名字 */
                    gadt_cur=NULL;
                }
            }
            expect(";");
            top_obj_commit(decl,decl_ln,galign,gconstexpr,TOP_VOLATILE);
            continue;
        }
top_fn_begin:                           /* DEF-DECL-MIX-01：混写的函数定义从这里接回常规路径 */
        expect("(");
        int noar = at(")");                  /* `f()`：形参个数未知（C 无原型声明） */
        Node*f=nnew(N_FUNC); f->fx->rettype=ret; f->fx->ret_adt=ret_adt; f->s=name; f->fx->is_static=fn_link_static(name,fn_static);
        /* DEF-PARAM-01（2026-12-10）：三张形参表原各按 32 分配、写入无边界检查——第 33 个形参起堆越界 + 栈越界
         * （padts 原是栈数组 Type *[32]），33–64 个报 internal、≥100 个编译器段错误。改成同步按需翻倍。 */
        int pcap=32;                      /* 三张表的公共容量 */
        f->fx->ptypes=malloc(sizeof(char*)*(size_t)pcap);
        f->fx->params =malloc(sizeof(char*)*(size_t)pcap);
        Type **padts=malloc(sizeof(Type*)*(size_t)pcap);   /* 各形参的语义类型，形参表读完后按个数分配登记 */
        if(!f->fx->ptypes||!f->fx->params||!padts){ fprintf(stderr,"trirv_cc: out of memory（形参表）\n"); exit(125); }
        if(!at(")")){
            int void_only = (ret_adt&&type_kind(ret_adt)==TY_VOID) && at("void")   /* C3b：语义判定 */
                            && tok_at(LEX.IPOS+1)->s && !strcmp(tok_at(LEX.IPOS+1)->s,")");
            if(void_only) take();              /* 吃掉 void，留给 expect(")") */
            if(!void_only){
                do{
                    if(accept("...")){ f->fx->variadic=1; break; }
                    if(at("void") && tok_at(LEX.IPOS+1)->s && !strcmp(tok_at(LEX.IPOS+1)->s,")")) {
                        take(); break;                     /* (void) 形参表：lookahead 再吃 */ 
                    }
                    if(f->fx->nparams>=pcap){      /* DEF-PARAM-01：三张表同步翻倍（写在任何一个形参之前） */
                        char **nt,**nn; Type **na;
                        pcap*=2;
                        nt=realloc(f->fx->ptypes,sizeof(char*)*(size_t)pcap);
                        nn=realloc(f->fx->params, sizeof(char*)*(size_t)pcap);
                        na=realloc(padts,          sizeof(Type*)*(size_t)pcap);
                        if(!nt||!nn||!na){ fprintf(stderr,"trirv_cc: out of memory（形参表扩容）\n"); exit(125); }
                        f->fx->ptypes=nt; f->fx->params=nn; padts=na;
                    }
                    Type *padt=NULL, *pldt=NULL;    /* 形参说明符的语义类型 / 布局类型 */
                    char*pt=parse_type_adt(&padt,&pldt,NULL,NULL);
                    PARAM_VOL=SYM.LAST_TYPE_VOLATILE;
                    padts[f->fx->nparams]=NULL;
                    Type *psem=NULL;                 /* 形参的语义类型：说明符与声明符按构造给出（C1-2） */
                    /* 函数类型的形参按 C 语义调整成函数指针（C11 6.7.6.3p8）。别名的布局串只是返回类型的串
                     * （"int"），此前这个形参被静默当成 int；这里补上指针层。 */
                    if(padt&&type_kind(padt)==TY_FUNC){
                        char pb[256]; snprintf(pb,sizeof(pb),"%s*",pt); pt=strdup(pb);
                        padt=type_ptr(CX.types,padt,0);
                    }
                    /* 括号声明符形参（M2-3a B1）按括号之后有没有函数后缀分两路（param_fn_suffix）：
                     * 有 = 函数指针，走下面的声明符文法；没有 = 指向数组的指针 (*p)[m][k]，运行期维度
                     * 留给 VMT 原循环。布局类型串两种都是 "T*"（本 ABI 指针等宽）。 */
                    if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")&&param_fn_suffix()){
                        /* 函数指针 / 函数指针数组形参，含原型里的无名形态 int (*)(int)：整个声明符交给文法
                         * （M2-3a B1）。此前只认 ( * 名 ) 后跟参数表这一种：参数表逐层跳过、类型只记 "T*"、
                         * 签名丢弃；数组与无名形态直接报错。语义类型 = 指向被指函数的指针
                         * （数组形参按 C 语义退化成指向首元素的指针）。 */
                        DclInfo pdi;
                        int pabs=0, psj=LEX.IPOS+1;      /* pabs：括号里只有指针、没有名字 */
                        char *pn;
                        while(tok_at(psj)->s&&!strcmp(tok_at(psj)->s,"*")) psj++;
                        if(tok_at(psj)->s&&!strcmp(tok_at(psj)->s,")")) pabs=1;
                        if(!decl_parse_dcl(padt,pldt,pabs,1,&pdi)){ decl_skip_param(); continue; }
                        if(pdi.fty){
                            cx_errorf("L%d: error: parameter '%s' is declared as a function type\n",
                                      cur()->line,pdi.name?pdi.name:"?");
                            decl_skip_param(); continue;
                        }
                        if(pabs){
                            char anbuf[32];
                            snprintf(anbuf,sizeof(anbuf),"_p%d",f->fx->nparams);
                            pn=strdup(anbuf);
                        } else pn=(char*)pdi.name;
                        pt=param_decay_lty(pdi.lty);
                        if(PARAM_VOL) vol_param_add(f,f->fx->nparams);
                        f->fx->ptypes[f->fx->nparams]=pt;
                        f->fx->params [f->fx->nparams]=pn;
                        if(pdi.type){
                            Type *pdt=pdi.type;          /* 数组形参退化：指向首元素 */
                            if(type_kind(pdt)==TY_ARRAY) pdt=type_ptr(CX.types,type_base(pdt),0);
                            padts[f->fx->nparams]=pdt;
                        }
                        f->fx->nparams++;
                        continue;                        /* 回 do-while 判定 "," */
                    }
                    if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")){
                        /* 指向数组的指针形参 (*p)[m][k]：括号后没有函数后缀，运行期维度走 VMT（P3）。 */
                        take();                          /* ( */
                        expect("*");
                        char*pn=take_name(cur()->line);               /* 名字 */
                        expect(")");                     /* ) */
                        char pdims[128]="";
                        char *pbase=strdup(pt);
                        Node *vd[VMT_MAXD]; long long vs[VMT_MAXD]; int srt[VMT_MAXD];
                        int pndim=0, prt=0;
                        while(at("[")){                   /* (*p)[N] 指向数组：静态内维保留 */
                            take(); decl_array_quals(); char cnt[32]=""; Node *dd=NULL; long long sc=-1;
                            if(!at("]")){
                                if(cur()->kind==TK_NUM){
                                    dd=NULL; sc=(long long)cur()->numw;
                                    array_dim_text(cnt,sizeof(cnt));
                                } else { dd=parse_expr(); prt++; snprintf(cnt,sizeof(cnt),"0"); sc=-1; }
                            }
                            expect("]");
                            if(pndim>=VMT_MAXD){ fprintf(stderr,"UNSUPPORTED: too many VLA dimensions\n"); exit(2); }
                            vd[pndim]=dd; vs[pndim]=sc; srt[pndim]=(dd!=NULL); pndim++;
                            char dtmp[160]; snprintf(dtmp,sizeof(dtmp),"[%s]",cnt);
                            strncat(pdims,dtmp,sizeof(pdims)-strlen(pdims)-1);
                        }
                        if(prt){
                            vmt_add_multi(f,f->fx->nparams,pndim,ty_bytes(pbase),vd,vs); /* TRV-TY-EXEMPT: vmt VMT 参数块尺寸（ABI 边界；已批豁免维持） C4 */
                            char pbuf[256]; snprintf(pbuf,sizeof(pbuf),"%s*",pbase); pt=strdup(pbuf);
                        } else {
                            /* 说明符是数组别名（typedef int G[2][3]; int f(G (*p)[2])）：p 指向「2 个 G」，
                               维度套在它的外层——int[2][2][3]*；按串接尾会得到 int[2][3][2]* */
                            Type *pab=dcl_arr_base(pldt,0);
                            char *ps=pab?dims_print(pab,vs,pndim):NULL;
                            if(ps){ char pbuf[256]; snprintf(pbuf,sizeof(pbuf),"%s*",ps); free(ps); pt=strdup(pbuf); }
                            else { char pbuf[256]; snprintf(pbuf,sizeof(pbuf),"%s%s*",pbase,pdims); pt=strdup(pbuf); }
                        }
                        {   /* 语义类型：说明符类型套上维度（运行期维度记成 VLA）再取指针 */
                            Type *S=padt; int i;
                            for(i=pndim-1;S&&i>=0;i--) S=type_array(CX.types,S,srt[i]?-1:vs[i],srt[i]?1:0);
                            if(S) padts[f->fx->nparams]=type_ptr(CX.types,S,0);
                        }
                        if(PARAM_VOL) vol_param_add(f,f->fx->nparams);
                        f->fx->ptypes[f->fx->nparams]=pt;
                        f->fx->params [f->fx->nparams]=pn;
                        f->fx->nparams++;
                        continue;                        /* 回 do-while 判定 "," */
                    }
                    /* const 限定词剥离（批次 6.3a：musl 原型 `const char *` 面——
                     * 参数语境 parse_type 不吃 const，先剥再解析） */
                    while(accept_qual()) { }
                    if(SYM.LAST_TYPE_VOLATILE) PARAM_VOL=1;
                    /* 匿名形参（批次 6.3a：musl 头文件原型 `void *memcpy(void *, …)`
                     * 面——parse_type 已吃掉 `*`，此处若当前 token 是 "," 或 ")"
                     * 即无名形参，合成占位名；有名字（含定义）走原路径 */
                    char*pn;
                    if(at(",")||at(")")){
                        char anbuf[32];                    /* 必须逐参 strdup——static 缓冲
                                                              会被下一个匿名形参覆写（悬垂） */
                        snprintf(anbuf,sizeof(anbuf),"_p%d",f->fx->nparams);
                        pn=strdup(anbuf);
                    } else {
                        pn=take_name(cur()->line);
                    }
                    /* 数组形参退化指针 */
                    pt=param_array_decay(f,pt,padt,pldt,&psem);
                    if(PARAM_VOL) vol_param_add(f,f->fx->nparams);
                    f->fx->ptypes[f->fx->nparams]=pt;
                    f->fx->params [f->fx->nparams]=pn;
                    padts[f->fx->nparams]=psem;
                    f->fx->nparams++;
                } while(accept(","));
            }
            if(f->fx->nparams>0){              /* 形参的语义类型表：按形参个数分配（原 memcpy 把份数静默截到 32） */
                f->fx->ptypes_adt=calloc(f->fx->nparams,sizeof(Type*));
                memcpy(f->fx->ptypes_adt,padts,sizeof(Type*)*(size_t)f->fx->nparams);
            }
        }
        free(padts);
        expect(")");
        /* 括号写法的函数：跳过声明符余下的部分 */
        if(fn_lp_end>=0){
            LEX.IPOS=dcl_end;
            fn_lp_end=-1;
        }
        skip_attr();
        if(accept(";")){                       /* 函数原型声明：只有签名，无体 */
            /* 2026-11-22 登记原型名：N_CALL 解析用它区分「原型/隐式声明 →
               符号直发 JAL（TRVO 导入期解析 / 链接期 scan_undef 收口）」与
               「彻底未声明的变量语境误用 → gen 报错」。此前原型被整体丢弃，
               原型-only 调用（如 qsort_tri 的 memcpy）落进 fn-ptr 形参合成的
               N_VAR 静默兜底——调用消失或跳错目标（潜伏错码，测试未踩到
               msort_wide 分支故长期未暴露）。 */
            proto_register(name,ret,ret_adt,f->fx->variadic,noar?-1:f->fx->nparams,
                           noar?NULL:f->fx->ptypes,noar?NULL:f->fx->ptypes_adt,fn_static);
            continue;                          /* 签名不参与代码生成；供调用的 FNRETS 在统一阶段建表 */
        }
        for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)){
                cx_errorf("link error: duplicate function '%s'\n",name);
            }
            { sym_open();                       /* B7：函数形参作用域——形参进统一表，体解析完截断 */
              for(int pi=0;pi<f->fx->nparams;pi++) if(f->fx->params[pi]) ptype_push(f->fx->params[pi],f->fx->ptypes_adt?f->fx->ptypes_adt[pi]:NULL);
              SYM.CUR_FN_RET=ret; SYM.CUR_FN_RET_ADT=ret_adt; SYM.CUR_FN_NAME=name;
              /* M3-04-3a-2：函数体（语句/声明/表达式）的 Node 负载建在本函数专属 Arena。
                 f 与 f->fx 已在上面的 nnew(N_FUNC) 创建——那时 CUR_EXT 为空，故 fx 本体
                 在持久 EXT_POOL，能活到 deferred 的最终 lower 与整个 gen 期。 */
              { Arena *a=calloc(1,sizeof(Arena));
                if(!a){ fprintf(stderr,"trirv_cc: out of memory（函数 ext arena）\n"); exit(125); }
                arena_init(a,FN_EXT_CHUNK);   /* 按函数负载体量取块，不用全文件默认块：见 FN_EXT_CHUNK */
                SYM.CUR_EXT=a; f->fx->fbody=parse_block(); SYM.CUR_EXT=NULL;   /* TRV-TEMP-FLOAT-GUARD：return 的转换检查 */
                f->fx->ext_arena=a; }
              SYM.CUR_FN_RET=NULL; SYM.CUR_FN_RET_ADT=NULL; SYM.CUR_FN_NAME=NULL;
              sym_close(); }
        hoist_static_walk(f->fx->fbody,name);   /* 1.4：局部 static 立即提升（staged） */
        SYM.NALND=0;                            /* M3-04-2b：ALND 只被本次 hoist 消费；键是局部声明
                                                   Node*（随后可能随 AST 释放被复用），必须清尾 */
        strings_collect(f->fx->fbody);          /* 1.5：字符串 occurrence（同 walk 序） */
        int need_defer=defer_scan(f->fx->fbody,f->fx);   /* 1.6：deferred 预扫 */
        if(need_defer){
            GROW(SYM.DEFER_FNS,SYM.CAPDEFER,SYM.NDEFER,int);
            SYM.DEFER_FNS[SYM.NDEFER++]=SYM.NFN;
            if(getenv("TRV_DEFER_DEBUG")) fprintf(stderr,"[defer] %s\n",name);
        }
        int fnsidx=SYM.NFN;
        symfn_add_ast(f, SYMFN_AST);
        fnret_add(f);                                   /* FNRETS 增量（流式下降期可查前序函数） */
        /* M3-04-δ 根修：已有前端诊断时不做流式下降。多错误恢复契约要求把整个
         * 文件的解析期诊断一次报全（旧流程 parse 全量 → err_gate），流式下降若
         * 在第一个出错的函数后继续 gen，会让 err_gate 提前退出而截断后续诊断。
         * 有错时留 AST 不下降：调用方（main）在 parse_program 后统一 err_gate
         * 退出，不产生任何产物；无错时照常 Parse-Lower-Free。 */
        if(!need_defer&&!CX.err_cnt) lower_function_now(fnsidx);   /* 1.3：可解析函数立即 Parse-Lower-Free */
    }
}

/* M3-04-β：hoisted static 追加到 HGLOB（不直接进 GLOBS——文件全局必须排在
 * hoisted 之前；tvo_import 之后再按 FNS 顺序合并）。同名合并语义同 global_add。 */
static Global* global_add_staged(const char*name,char*ty,int size,Node*init,Type *adt){
    Global*ex=global_find(name);
    if(ex){
        int ex_init=(ex->init!=NULL);
        int nw_init=(init!=NULL);
        if(ex_init&&nw_init&&!ex->weak){
            fprintf(stderr,"link error: duplicate global '%s'（双方均有初始化）\n",name);
            exit(1);
        }
        if(size>ex->size) ex->size=size;
        if(nw_init&&(!ex_init||ex->weak)){ ex->init=init; ex->weak=0; }
        if(adt) ex->adt=adt;
        return ex;
    }
    GROW(SYM.HGLOB,SYM.CAPHGLOB,SYM.NHGLOB,Global);
    Global*g=&SYM.HGLOB[SYM.NHGLOB++];
    memset(g,0,sizeof(*g));
    g->name=strdup(name); g->ty=strdup(ty); g->size=size; g->init=init; g->adt=adt;
    return g;
}
/* M3-04-3a-2：hoisted static 初值 AST 的 ext 负载重挂。
 * 函数体的 Node 负载归本函数 Arena（lower 末尾 destroy），而 static 局部声明的初值子树
 * 在 hoist 时已转移给 Global.init（无论函数是否 deferred，初值都活到全局数据生成之后）。
 * 这里把子树里每个节点的负载结构（dx/fx/lx/cx）按同尺寸复制进持久 GINIT_POOL 再改指针；
 * 负载里的数组（items/args/dinit/dnames…）是独立的 heap 分配，随 init AST 自己存活，不复制。
 * 重挂的 kind 必须覆盖解析期所有能拿到 ext 负载的节点：nnew 挂载的 5 类
 * （N_DECL / N_FUNC / N_BLOCK,N_INITLIST,N_SWITCH / N_CALL / N_SIZEOF）之外，
 * N_CAST、N_COMPOUND、N_VAARG 的 cx 也是 parse 期 ext_alloc 出来的（强转/复合字面量/
 * va_arg 的目标语义类型，见 parse_unary 与 va_arg 分支）；漏掉这三类，arena 销毁后
 * ast_deep_check / ast_release_flush / expr_type_adt 就会读到已释放的负载。 */
static void *ginit_rehome(void *p,size_t n){
    void *q;
    if(!p) return NULL;
    /* M3-04-3a-2：本池只装 hoisted init 的 ~224 B 负载，首次分配同样按函数负载粒度
       定块（全零 Arena 用默认块也能工作，但会在堆峰值点白占一个 38,880 tryte 的默认
       块；理由见 FN_EXT_CHUNK）。chunk==0 即从未初始化（本池没有别的 arena_init 调用）。 */
    if(SYM.GINIT_POOL.chunk==0) arena_init(&SYM.GINIT_POOL,FN_EXT_CHUNK);
    q=arena_alloc(&SYM.GINIT_POOL,n);
    if(!q){ fprintf(stderr,"trirv_cc: out of memory（hoisted init 负载）\n"); exit(125); }
    memcpy(q,p,n);
    return q;
}
static void hoist_rehome(Node*n){
    if(!n) return;
    switch(n->k){
    case N_DECL:   n->dx=(NodeDeclExt*)ginit_rehome(n->dx,sizeof(NodeDeclExt)); break;
    case N_FUNC:   n->fx=(NodeFuncExt*)ginit_rehome(n->fx,sizeof(NodeFuncExt)); break;
    case N_BLOCK: case N_INITLIST: case N_SWITCH:
                   n->lx=(NodeListExt*)ginit_rehome(n->lx,sizeof(NodeListExt)); break;
    case N_CALL: case N_SIZEOF: case N_CAST: case N_COMPOUND: case N_VAARG:
                   n->cx=(NodeCallExt*)ginit_rehome(n->cx,sizeof(NodeCallExt)); break;
    default: break;
    }
    { Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
      for(int i=0;i<10;i++) hoist_rehome(all[i]); }
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) hoist_rehome(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) hoist_rehome(n->cx->args[i]);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) hoist_rehome(n->dx->dinit[i]);
}
static void hoist_static_walk(Node*n,const char*fn){
    if(!n) return;
    if(n->k==N_DECL && n->dx->is_static){
        n->dx->dgnames=calloc(64,sizeof(char*));
        for(int i=0;i<n->dx->ndecls;i++){
            char gname[256];
            snprintf(gname,sizeof(gname),"__static_%s_%d",fn?fn:"g",SYM.STATIC_SEQ++);
            /* 初值所有权转移给 Global；strings_walk(GLOBS[i].init) 负责字符串
             * 地址分配。非常量初值由 global_init_data 诚实拒绝。
             * M3-04-3a-2：转移前先把初值子树的负载重挂到持久 GINIT_POOL——
             * 函数 Arena 销毁后 Global.init 仍被 gen_glob_data 使用。 */
            hoist_rehome(n->dx->dinit[i]);
            {   Global*hg=global_add_staged(gname,n->dx->dtypes[i],0,n->dx->dinit[i],
                                    n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL);
                hg->align=alnd_of(n,i); }          /* C11 _Alignas 局部 static；语义类型随局部声明带过去 */
            n->dx->dgnames[i]=strdup(gname);
            n->dx->dinit[i]=NULL;
        }
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) hoist_static_walk(all[i],fn);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) hoist_static_walk(n->lx->items[i],fn);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) hoist_static_walk(n->cx->args[i],fn);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) hoist_static_walk(n->dx->dinit[i],fn);
}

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
    int IN_CX_INIT;         /* U3：正在初始化复数载体 struct（re/im 整数载荷不得走 FCVT） */
    int HIR_FREED;          /* A15：记录已整体归还（cg_out_release）= 阶段 S3。单调置位、不复位：
                               释放之后 NREC/BLOCKS/RECF 全为 0，与「还没开始编」的 S0 同形，
                               只能靠这个标记区分——否则 S3 会被误读成 S0（对已释放对象跑校验）。 */
    int CUR_LOWER_FN;       /* 当前下降函数 FNS 下标（-1=不在函数下降） */
    int HIR_CALL_DEPTH;     /* F3-a-17 CALL-POS：H_CALL 发射期的嵌套深度（镜像 NodeCallExt.argblk） */
    int *LBL_SEQ_FN;        /* newlbl 创建序：函数下标 */
    int *LBL_SEQ_ATOM;      /* newlbl 创建序：atom id */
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
    char **ATOM_NAME;     /* 名字 -> atom id（进程内临时编号，不落盘） */
    int NATOM;
    int CAPATOM;
    int *ATOM_H;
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
        /* C11 _Alignas（2026-12-05）：生效对齐 = align_effective(自然, align)；不弱于 9
         * 的请求取 lcm（_Alignas(16) int → 144 = lcm(9,16)），char _Alignas(8) → 8。
         * 无 _Alignas 的对象保持原 9 对齐——既有全局布局逐字节不变。 */
        int galn=9;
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
            enc_word(strnode->straddr,g->data,9);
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
        if(r->off<0||r->off+9>g->size){ fprintf(stderr,"link error: 重定位越界（%s+%d）\n",r->gname,r->off); exit(1); }
        enc_word(a,g->data+r->off,9);
    }
}

/* ===================== M3-02：定长指令记录缓冲 =====================
 * 汇编文本行池 + OUT 指针数组（M3-0 实测 4,859,296 tryte）退役，改为一字
 * 记录（guest long long = 9 tryte；host 64-bit 足以容纳 3^37）：
 *   trits 0..4 kind | 5..19 A | 20..29 B | 30..36 C
 * kind: 0 EMPTY、1 LABEL、2 RAW、3 RAW_SYM、4 SYM、5 DELETED、8+ITAB 指令。
 * A：atom id / 立即数+BIAS / RAW 文本 id；B：B0=b0、B1=b1（寄存器各 5 trit）；
 * C：C0=c0（5 trit）+ f0/f1。打包只用 * / %（自举子集禁位运算）。
 * B1 阶段：emitf 仍格式化文本，rec_from_line 立即解析成记录并做往返校验；
 * 汇编/导出按记录 rec_text 还原原文，走既有 asm_line/tvo_export_line 路径
 * （B2 再去掉 format+parse）。RAW 回退保证任何非规范行逐字节保留。 */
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

static long long rec_pack(int kind,int a,int b,int c){
    /* D3 已回退（D1 根因修复后）：直接常量形式。mul_chain_cost 的规模守卫
     * 保证 3^20/3^30 量级常量乘法一律走通用乘法，不再进入展开循环。 */
    return (long long)kind + 243LL*(long long)a
         + REC_T20*(long long)b + REC_T30*(long long)c;
}
/* 补标记：只做一次加法，不重打包。ts==0 时原值不变（默认 NONE 即「未设置」）。
 * 3^37 是 3^5 / 3^15 / 3^20 / 3^30 的公倍数，故 kind/A/B/C 四个访问器读数不受影响。 */
static long long rec_at(long long r,int ts){
    return ts?(r+REC_T37*(long long)ts):r;
}
static long long rec_pack_ts(int kind,int a,int b,int c,int ts){
    return rec_at(rec_pack(kind,a,b,c),ts);
}
static int rec_tsrc(long long r){ return (int)((r/REC_T37)%9); }   /* 2 trit 字段：四值取 0..3 */
static int rec_kind(long long r){ return (int)(r%243LL); }
static int rec_a(long long r){ return (int)((r/243LL)%REC_T15); }
static int rec_b(long long r){ return (int)((r/REC_T20)%REC_T10); }
static int rec_c(long long r){ return (int)((r/REC_T30)%REC_T7); }
static int rec_b0(long long r){ return rec_b(r)%243; }
static int rec_b1(long long r){ return rec_b(r)/243; }
static int rec_c0(long long r){ return rec_c(r)%243; }
static int rec_bpack(int b0,int b1){ return b0+243*b1; }
static int rec_cpack(int c0,int f0,int f1){ return c0+243*f0+729*f1; }
/* M3-3c A08 白盒自检：第 38 trit 的标记不得扰动 kind/A/B/C 四个既有字段。
 * 只在 TRV_REC_SELFTEST=1 时由 main 调用（产物行为零影响）。返回失败条数。 */
static int rec_tsrc_selftest(void){
    /* 样本一律取各字段的定义域内值（A/B/C 是打包的无符号字段，负数不在域内） */
    static const int KV[5]={0,1,7,242,13};
    static const int AV[5]={0,1,242,797161,14348906};
    static const int BV[5]={0,1,242,59048,59047};
    static const int CV[5]={0,1,242,2186,2185};
    int checks=0,bad=0;
    for(int ts=TY_SRC_NONE;ts<=TY_SRC_NA;ts++){
        for(int i=0;i<5;i++)for(int j=0;j<5;j++)for(int k=0;k<5;k++)for(int m=0;m<5;m++){
            long long r=rec_pack_ts(KV[i],AV[j],BV[k],CV[m],ts);
            checks++;
            if(rec_tsrc(r)!=ts||rec_kind(r)!=KV[i]||rec_a(r)!=AV[j]
               ||rec_b(r)!=BV[k]||rec_c(r)!=CV[m]){
                bad++;
                fprintf(stderr,"SELFTEST drift ts=%d/%d k=%d/%d a=%d/%d b=%d/%d c=%d/%d\n",
                    rec_tsrc(r),ts,rec_kind(r),KV[i],rec_a(r),AV[j],rec_b(r),BV[k],rec_c(r),CV[m]);
            }
        }
    }
    printf("TSRC_SELFTEST %s checks=%d bad=%d\n",bad?"FAIL":"OK",checks,bad);
    return bad;
}

/* ---- atom 表：名字 <-> 稳定 id ---- */
static unsigned atom_hash(const char*s){
    unsigned h=5381;
    while(*s) h=h*33u+(unsigned char)*s++;
    return h;
}
static void atom_rehash(int cap){
    int *nh=malloc((size_t)cap*sizeof(int));
    if(!nh){ fprintf(stderr,"trirv_cc: out of memory（atom 表）\n"); exit(125); }
    for(int i=0;i<cap;i++) nh[i]=0;
    for(int i=0;i<CG.NATOM;i++){
        unsigned k=atom_hash(CG.ATOM_NAME[i])%(unsigned)cap;
        while(nh[k]) k=(k+1)%(unsigned)cap;
        nh[k]=i+1;
    }
    free(CG.ATOM_H);
    CG.ATOM_H=nh;
    CG.ATOM_CAP=cap;
}
static int atom_intern(const char*s){
    if(!CG.ATOM_CAP) atom_rehash(6561);
    else if((CG.NATOM+1)*10>CG.ATOM_CAP*7) atom_rehash(CG.ATOM_CAP*2);
    unsigned cap=(unsigned)CG.ATOM_CAP, k=atom_hash(s)%cap;
    while(CG.ATOM_H[k]){
        int id=CG.ATOM_H[k]-1;
        if(!strcmp(CG.ATOM_NAME[id],s)) return id;
        k=(k+1)%cap;
    }
    GROW(CG.ATOM_NAME,CG.CAPATOM,CG.NATOM,sizeof(char*));
    CG.ATOM_NAME[CG.NATOM]=strdup(s);
    CG.ATOM_H[k]=CG.NATOM+1;
    return CG.NATOM++;
}
static int atom_lookup(const char*s){
    if(!CG.ATOM_CAP) return -1;
    unsigned cap=(unsigned)CG.ATOM_CAP, k=atom_hash(s)%cap;
    while(CG.ATOM_H[k]){
        int id=CG.ATOM_H[k]-1;
        if(!strcmp(CG.ATOM_NAME[id],s)) return id;
        k=(k+1)%cap;
    }
    return -1;
}
static const char* atom_name(int id){
    if(id<0||id>=CG.NATOM) return "";
    return CG.ATOM_NAME[id];
}

/* ---- RAW 原文池 ---- */
static int raw_add(const char*s){
    GROW(CG.RAW_TXT,CG.CAPRAW,CG.NRAW,sizeof(char*));
    CG.RAW_TXT[CG.NRAW]=strdup(s);
    return CG.NRAW++;
}
static const char* raw_get(int id){
    if(id<0||id>=CG.NRAW) return "";
    return CG.RAW_TXT[id];
}

/* ---- 记录存储：slab 增量；拼接后为 RECF 的 slab 视图（P2：去单块） ---- */
static long long* rec_slot(int i){ return &CG.REC_SLABS[i/REC_SLAB][i%REC_SLAB]; }
/* P2：RECF slab 视图分配——整程序记录按 REC_SLAB 条一片，每片小请求填现存空洞。
 * *out_ns 返回片数；第 i 条在 v[i/REC_SLAB][i%REC_SLAB]。 */
static long long** rec_view_new(int n,int *out_ns){
    int ns=(n+REC_SLAB-1)/REC_SLAB;
    long long **v=calloc((size_t)ns,sizeof(long long*));
    if(!v){ fprintf(stderr,"trirv_cc: out of memory（记录视图表）\n"); exit(125); }
    for(int s=0;s<ns;s++){
        v[s]=malloc(sizeof(long long)*REC_SLAB);
        if(!v[s]){ fprintf(stderr,"trirv_cc: out of memory（记录视图 slab）\n"); exit(125); }
    }
    *out_ns=ns;
    return v;
}
static void rec_view_free(void){
    for(int s=0;s<CG.NRECF_SLABS;s++) free(CG.RECF_SLABS[s]);
    free(CG.RECF_SLABS);
    CG.RECF_SLABS=NULL; CG.NRECF_SLABS=0;
}
/* W5.1b-3 T3：最终编码逐片消费记录后归还 slab，供同尺寸的 PG 块复用。 */
static void rec_view_drop(int s){
    if(CG.RECF_SLABS&&s>=0&&s<CG.NRECF_SLABS&&CG.RECF_SLABS[s]){
        free(CG.RECF_SLABS[s]); CG.RECF_SLABS[s]=NULL;
    }
}
static void rec_view_drop_step(int *s,int *n){
    if(++*n==REC_SLAB){ rec_view_drop(*s); (*s)++; *n=0; }
}
static long long rec_getv(int i){ return CG.RECF_SLABS?CG.RECF_SLABS[i/REC_SLAB][i%REC_SLAB]:*rec_slot(i); }
static void rec_setv(int i,long long v){ if(CG.RECF_SLABS) CG.RECF_SLABS[i/REC_SLAB][i%REC_SLAB]=v; else *rec_slot(i)=v; }
static void rec_push(long long r){
    if(!CG.REC_LIMIT){
        const char*e=getenv("TRV_REC_MAX");
        CG.REC_LIMIT=e?atoi(e):4000000;
        if(CG.REC_LIMIT<1) CG.REC_LIMIT=4000000;
    }
    if(CG.NREC>=CG.REC_LIMIT){
        fprintf(stderr,"trirv_cc: 记录数超上限（%d，疑似展开失控）\n",CG.REC_LIMIT);
        exit(125);
    }
    int s=CG.NREC/REC_SLAB;
    if(s>=CG.NREC_SLABS){
        GROW(CG.REC_SLABS,CG.CAPREC_SLABS,CG.NREC_SLABS,sizeof(long long*));
        CG.REC_SLABS[s]=malloc(sizeof(long long)*REC_SLAB);
        if(!CG.REC_SLABS[s]){ fprintf(stderr,"trirv_cc: out of memory（记录 slab）\n"); exit(125); }
        CG.NREC_SLABS=s+1;
    }
    CG.REC_SLABS[s][CG.NREC%REC_SLAB]=r;
    CG.NREC++;
}
static void rec_reset(void){
    for(int i=0;i<CG.NRAW;i++) free(CG.RAW_TXT[i]);
    CG.NRAW=0; CG.NREC=0;
    if(CG.RECF_SLABS) rec_view_free();   /* 窥孔重建/pass 切换前：整片归还视图 */
}
/* M3-04：函数级记录块。begin 清空当前流；end 把当前流拷成独立块。 */
/* 层 3（O-1c）的扫描点就是**封块这一刻**：块内恰好是单个函数的记录流（同帧同块才有配对意义），
 * 而且封块对每个块只发生一次——天然不会像「每次 mutator 校验都扫活块」那样重复计数。
 * 拼接（append_fblocks）只是平移同一批 recs 指针，不再重扫。 */
static int hir_l3_scan_block(const RecBlock *blk);
static void rec_stream_clear(void){ CG.NREC=0; }
static void rec_block_begin(void){ rec_stream_clear(); }
static void rec_block_end(void){
    if(!CG.NREC) return;
    if(CG.NBLOCKS>=CG.CAPBLOCKS){
        int nc=CG.CAPBLOCKS?CG.CAPBLOCKS*2:16;
        RecBlock *nb=realloc(CG.BLOCKS,(size_t)nc*sizeof(RecBlock));
        if(!nb){ fprintf(stderr,"trirv_cc: out of memory（记录块表）\n"); exit(125); }
        CG.BLOCKS=nb; CG.CAPBLOCKS=nc;
    }
    long long *b=malloc(sizeof(long long)*(size_t)CG.NREC);
    if(!b){ fprintf(stderr,"trirv_cc: out of memory（记录块）\n"); exit(125); }
    for(int i=0;i<CG.NREC;i++) b[i]=rec_getv(i);
    CG.BLOCKS[CG.NBLOCKS].recs=b;
    CG.BLOCKS[CG.NBLOCKS].nrec=CG.NREC;
    CG.BLOCKS[CG.NBLOCKS].frame=0;
    CG.BLOCKS[CG.NBLOCKS].isfn=0;      /* A15：普通块（无栈帧语义，层 2 帧内偏移校验不适用） */
    CG.NBLOCKS++;
    (void)hir_l3_scan_block(&CG.BLOCKS[CG.NBLOCKS-1]);   /* 层 3：只报线索，返回值丢弃 */
    rec_stream_clear();
}
/* M3-04-δ：把当前流收成 FBLOCKS[fnsidx]（按 FNS 下标存放，deferred 可后填）。 */
static void rec_block_end_keep(int fnsidx){
    if(!CG.NREC) return;
    if(fnsidx<0){ rec_block_end(); return; }
    if(fnsidx>=CG.NFBLOCKS){
        int nc=CG.NFBLOCKS?CG.NFBLOCKS*2:256;
        while(nc<=fnsidx) nc*=2;
        RecBlock *nb=realloc(CG.FBLOCKS,(size_t)nc*sizeof(RecBlock));
        if(!nb){ fprintf(stderr,"trirv_cc: out of memory（函数块表）\n"); exit(125); }
        for(int i=CG.NFBLOCKS;i<nc;i++){ nb[i].recs=NULL; nb[i].nrec=0; nb[i].frame=0; nb[i].isfn=0; }
        CG.FBLOCKS=nb; CG.NFBLOCKS=nc;
    }
    long long *b=malloc(sizeof(long long)*(size_t)CG.NREC);
    if(!b){ fprintf(stderr,"trirv_cc: out of memory（函数块）\n"); exit(125); }
    for(int i=0;i<CG.NREC;i++) b[i]=rec_getv(i);
    CG.FBLOCKS[fnsidx].recs=b;
    CG.FBLOCKS[fnsidx].nrec=CG.NREC;
    CG.FBLOCKS[fnsidx].frame=CG.CUR_FRAME;
    CG.FBLOCKS[fnsidx].isfn=1;         /* A15：函数块（帧大小未知时 frame=0，仍算函数块） */
    (void)hir_l3_scan_block(&CG.FBLOCKS[fnsidx]);       /* 层 3：封块即扫，一次且仅一次 */
    rec_stream_clear();
}
/* 按 FNS 序把 FBLOCKS 平移进 BLOCKS（_start 块已在 BLOCKS[0]）。 */
static void rec_block_append_fblocks(int nfn){
    for(int i=0;i<nfn;i++){
        if(i>=CG.NFBLOCKS||!CG.FBLOCKS[i].nrec) continue;
        if(CG.NBLOCKS>=CG.CAPBLOCKS){
            int nc=CG.CAPBLOCKS?CG.CAPBLOCKS*2:16;
            RecBlock *nb=realloc(CG.BLOCKS,(size_t)nc*sizeof(RecBlock));
            if(!nb){ fprintf(stderr,"trirv_cc: out of memory（块表）\n"); exit(125); }
            CG.BLOCKS=nb; CG.CAPBLOCKS=nc;
        }
        CG.BLOCKS[CG.NBLOCKS]=CG.FBLOCKS[i];
        CG.NBLOCKS++;
        CG.FBLOCKS[i].recs=NULL;
        CG.FBLOCKS[i].nrec=0;
    }
}
/* 按序拼接：所有块（发射顺序）→ 当前流 → RECF 的 slab 视图；消费端保持扁平视图（rec_getv）。 */
static void rec_concat_blocks(void){
    if(CG.RECF_SLABS) return;
    int total=CG.NREC;
    for(int b=0;b<CG.NBLOCKS;b++) total+=CG.BLOCKS[b].nrec;
    if(!total) return;
    int ns=0;
    long long **v=rec_view_new(total,&ns);   /* P2：每片 REC_SLAB 条，不再申请 total×8 单块大请求 */
    int k=0;
    for(int b=0;b<CG.NBLOCKS;b++){
        for(int i=0;i<CG.BLOCKS[b].nrec;i++){ v[k/REC_SLAB][k%REC_SLAB]=CG.BLOCKS[b].recs[i]; k++; }
        free(CG.BLOCKS[b].recs);
    }
    free(CG.BLOCKS);
    CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.CAPBLOCKS=0;
    for(int i=0;i<CG.NREC;i++){ v[k/REC_SLAB][k%REC_SLAB]=rec_getv(i); k++; }
    for(int s=0;s<CG.NREC_SLABS;s++) free(CG.REC_SLABS[s]);
    free(CG.REC_SLABS);
    CG.REC_SLABS=NULL; CG.NREC_SLABS=0; CG.CAPREC_SLABS=0;
    CG.RECF_SLABS=v; CG.NRECF_SLABS=ns; CG.NREC=total;
}
static void rec_finalize(void){
    if(CG.RECF_SLABS||!CG.NREC) return;
    int total=CG.NREC, ns=0;
    long long **v=rec_view_new(total,&ns);
    for(int i=0;i<total;i++){ v[i/REC_SLAB][i%REC_SLAB]=rec_getv(i); }
    for(int s=0;s<CG.NREC_SLABS;s++) free(CG.REC_SLABS[s]);
    free(CG.REC_SLABS);
    CG.REC_SLABS=NULL; CG.NREC_SLABS=0; CG.CAPREC_SLABS=0;
    CG.RECF_SLABS=v; CG.NRECF_SLABS=ns;
}

/* ---- M3-3c / A14：HIR 变更后验证的唯一入口（ADR-54；契约见 docs/arch/hir-verify-infrastructure.md §三）----
 * 四条契约：
 *  1. 任何改记录流的函数（mutator）返回前必须调 hir_verify_stage——锁 G-M3-5a 检查名单内必调；
 *  2. hir_verify_record / hir_verify_function 只许被 hir_verify_stage 调用——锁 G-M3-5b 检查入口唯一；
 *  3. 新增 mutator 必须登记 MUTATOR_REGISTRY——锁 G-M3-5c 反向扫描「写记录字」的函数；
 *  4. 开关只能加严：TRV_VERIFY=strict 把阶段不符升为 exit(4)；不存在「关掉校验」的开关。
 *
 * 本笔（A14）只落契约与阶段判据。层 1（A12）/ 层 2（A13）的实现位是下面两个函数，当前返回
 * HIR_UNIMPL——这是「契约已接、检查未实现」的**显式**状态，不许读成 HIR_CLOSED（读成 CLOSED 就是假绿）。
 *
 * 阶段判据只读对象状态（RECF / NBLOCKS），**不接受调用方自报**：否则会出现「调用点声明 S1、对象其实
 * 已拼好」这种自欺。S0 = 记录在 slab 流里、无块；S1 = 已封块（BLOCKS 有货、尚未拼接）；
 * S2 = 已拼接（RECF 持有整程序、块表已释放）；S3 = 已编码 / 已释放，不校验。
 */
typedef enum { HIR_CLOSED=0, HIR_PARTIAL=1, HIR_REJECT=2, HIR_UNIMPL=3 } HirVerdict;
/* A15：五个阶段常量（S1 拆成 S1a / S1b —— **同一封块动作的两种归属，不是流水线两步**）。
 * 判据来自对象状态，两条独立依据：① 块在不在、在哪张表；② 块的 isfn 位。
 *   S1_FN  = FBLOCKS 有货且 BLOCKS 还空（只封了函数块、_start 还没发）
 *   S1_ORD = BLOCKS 有货（_start / TRVO 导入块 / 已平移进来的函数块）
 * 两个常量分开是硬要求（H-9）：合并成一个 S1 再在函数里 if，迟早有人拿 `frame==0` 当阶段判据。 */
typedef enum {
    HIR_S0_OPEN   = 0,   /* 记录在 slab 流、无块 */
    HIR_S1_FN     = 1,   /* 已封函数块（FBLOCKS），未平移 */
    HIR_S1_ORD    = 2,   /* 块表已开（BLOCKS 有货；FBLOCKS 可能仍有未平移残留） */
    HIR_S2_CONCAT = 3,   /* 已拼接：RECF 持整程序 */
    HIR_S3_DONE   = 4    /* 已编码 / 已释放：**不校验**（对象已没了，任何校验都是 UAF） */
} HirStage;

typedef struct { int pass, unimpl, partial, reject, stage_bad; } HirVStat;
static HirVStat HIRV;
static int hir_stage_quiet;   /* A15：阶段自检期间压掉预期内的诊断打印 */

/* A14：mutator 登记表。新增任何「改记录流」的函数必须在此登记，否则锁 G-M3-5c（反向扫描
 * 写记录字的函数）会红。expect = 该函数返回前那次校验的期望阶段；锁会核对它与调用点字面量一致
 * ——两处漂移比漏登记更难发现，所以表必须被锁读，不能只当注释。 */
typedef struct { const char *fn; int expect; } MutatorDef;
static const MutatorDef MUTATOR_REGISTRY[] = {
    {"drop_jump_to_next", HIR_S1_ORD},   /* append_fblocks 之后：BLOCKS 有货 */
    {"relabel_fns_order", HIR_S1_ORD},   /* _start 块已封：BLOCKS[0] 在，FBLOCKS 仍有货 */
    {"peephole",          HIR_S0_OPEN},  /* rec_reset 释放 RECF 后重建到 slab 流 */
    {NULL, 0}
};

/* DiagSink（G-M3-5 签名第三参）：每次校验的诊断落在这里，层 1/层 2 的实现（A12/A13）会在
 * 这里填具体原因；`who` 用于核对调用者与登记表一致（锁 5a'）。 */
typedef struct { const char *who; int stage_bad; const char *last; } RecDiag;
static RecDiag HIRV_DG_DROP  = {"drop_jump_to_next",0,NULL};
static RecDiag HIRV_DG_RELBL = {"relabel_fns_order",0,NULL};
static RecDiag HIRV_DG_PEEP  = {"peephole",0,NULL};
static RecDiag HIRV_DG_PASS_PRE  = {"pass-chain/pre",0,NULL};   /* G-M3-1：Pass 链前独立校验 */
static RecDiag HIRV_DG_PASS_POST = {"pass-chain/post",0,NULL};  /* G-M3-1：Pass 链后独立校验 */

static const char* hir_stage_name(int s){
    switch(s){
    case HIR_S0_OPEN:   return "S0-OPEN";
    case HIR_S1_FN:     return "S1a-FN";
    case HIR_S1_ORD:    return "S1b-ORD";
    case HIR_S2_CONCAT: return "S2-CONCAT";
    case HIR_S3_DONE:   return "S3-DONE";
    default:            return "S?";
    }
}
/* ---- A15：活块视图（层 1 / 层 2 共用的唯一枚举口径）----
 * 此前层 1/层 2 在 S1 只看 `CG.BLOCKS`，而 `relabel_fns_order` 那个时点函数体全在 `FBLOCKS` 里、
 * BLOCKS 只有 `_start` 一块 —— 也就是说几十条记录的重写**没有一条被校过**（后续 S2 尾段才补上，
 * 但那时已经拼平、块级帧检查做不了了）。活块视图把两处并起来：先 FBLOCKS 里 `nrec>0` 的残留，
 * 再 BLOCKS 现有块，`isfn` 位随块走，所以平移之后仍分得出函数块与普通块。 */
static int hir_fb_live_n(void){
    int n=0;
    for(int i=0;i<CG.NFBLOCKS;i++) if(CG.FBLOCKS[i].nrec>0) n++;
    return n;
}
static int hir_live_n(void){ return hir_fb_live_n()+CG.NBLOCKS; }
static const RecBlock* hir_live_at(int k){
    for(int i=0;i<CG.NFBLOCKS;i++){
        if(CG.FBLOCKS[i].nrec<=0) continue;
        if(k--==0) return &CG.FBLOCKS[i];
    }
    for(int b=0;b<CG.NBLOCKS;b++){ if(k--==0) return &CG.BLOCKS[b]; }
    return NULL;
}
static int hir_stage_of(void){          /* 唯一判据来源：只读对象状态（表归属 + isfn + 释放标记） */
    if(CG.HIR_FREED)   return HIR_S3_DONE;
    if(CG.RECF_SLABS)  return HIR_S2_CONCAT;
    if(CG.NBLOCKS>0)   return HIR_S1_ORD;
    if(hir_fb_live_n())return HIR_S1_FN;
    return HIR_S0_OPEN;
}
/* 层 1：逐记录字段自洽（A12；A16 改成表驱动）。四条判据全部是「单记录 + 表」可判的，不做数据流：
 *   ① type_src 域：占 trit 37..38（基址 3^37），四值 0..3；4..8 非法（A08 定案）。
 *   ② 打包可逆：rec_pack_ts(kind,a,b,c,ts) 必须还原出原字——抓「字段溢出到 39 trit 之外」和脏字。
 *   ③ kind 域：必须命中 `REC_SPEC[]` 的某一行（0..4 结构记录 + 指令区间），**5..7 是保留空洞**。
 *   ④ 逐 kind 字段取值域：由表里的 `a_dom / b_dom / c_dom` 决定（见 DOM_* 码）。
 * 报错上限 8 条（`HIR_L1_MAX_REPORT`）：首错之后的刷屏会把真正的根因埋掉。
 *
 * **A16 为什么改成查表**：原来是散在 `if` 链里的逐 kind 判定，新增一种记录要同时改四处（打包、
 * rec_text、层 1、锁），漏一处就是「表与校验器两张皮」。表只装**结构性**约束（kind 集合、允许的
 * type_src、字段取值域、允许阶段），**语义性**约束（标签可解析、帧内偏移、调用签名）不进表——
 * 它们要数据流，装不进表，硬塞等于把表变成第二套代码。
 * 表的用例由表自己生成（`hir_l1_selftest` 逐行遍历），条数由锁按同一张表独立重算——两边算出的
 * 数不一致即红，这是「表改了校验器没改 / 校验器改了表没改」的机检口径。 */
/* ITAB 末尾有 `{NULL,0,0,0,0}` 哨兵——`sizeof` 会把哨兵算成一条，这里按名字数到哨兵为止。 */
static int hir_itab_n(void){ int n=0; while(ITAB[n].n) n++; return n; }
#define HIR_L1_MAX_REPORT 8
static int hir_l1_reports, hir_l1_fails, hir_l1_quiet;
static int hir_l1_checked;   /* A15：真被逐条看过的记录数（阶段视图覆盖面的度量，不是通过数）*/

/* ---- A16：结构性规格表（REC_SPEC）----
 * 字段取值域用码表示，判定在 `hir_l1_dom` 一处：表只声明「该字段属于哪个域」，
 * 不把 `CG.NATOM` / `CG.NRAW` / ITAB 的具体数字写进表（写死数字必然与运行期漂移）。 */
#define DOM_ANY  0   /* 不约束：B/C 是指令操作数编码；A 是指令的操作数/立即数 */
#define DOM_ZERO 1   /* 必须为 0 */
#define DOM_ATOM 2   /* 0 <= v < CG.NATOM */
#define DOM_RAW  3   /* 0 <= v < CG.NRAW */
/* 允许的 type_src 用**闭区间**表示（不用位掩码——本征方言里 `& | ^` 是逐 trit 取 min/max/XOR、
 * `<<` 是 ×3^k，词法锁禁止在编译器源码里用位标志，A16 第一版就是被这条当场拦下的）。
 * 下界从 `TY_SRC_ADT` 起：`NONE` 被任何 kind 排除（A09 硬指标 none=0 是全局口径，不许某行开例外）。
 * 为什么不按 kind 再收紧（例如「只让 LABEL 收 NA」）：发射点目前用 NA 标结构记录、ADT 标带类型的指令，
 * 但「结构记录是否可能带 ADT」没有实测证据；没有证据的收紧就是**新增误报面**。要收紧先补全语料实测。 */
#define TS_OK_LO TY_SRC_ADT
#define TS_OK_HI TY_SRC_NA
/* 允许出现的阶段也写成闭区间（S3 不校验，故上界是 S2）。当前所有 kind 在封块前后都合法，
 * 所以全行同一个区间；锁核对「全行一致」——收窄某行等于让该 kind 在某阶段免检，必须显式讨论。 */
#define ST_OK_LO HIR_S0_OPEN
#define ST_OK_HI HIR_S2_CONCAT

typedef struct {
    const char *nm;              /* 行名（诊断用；指令行用 "INS" 代表整个指令区间） */
    int kind;                    /* 精确 kind；-1 = 指令区间（kind >= REC_KIND_INS） */
    int ts_lo, ts_hi;            /* 允许的 type_src 闭区间 */
    int a_dom, b_dom, c_dom;     /* 三个字段的取值域码 */
    int st_lo, st_hi;            /* 允许出现的阶段闭区间 */
} RecSpec;

static const RecSpec REC_SPEC[] = {
    /*   行名       kind             tsrc 区间           A         B         C         阶段区间 */
    { "EMPTY",  REC_KIND_EMPTY,  TS_OK_LO, TS_OK_HI, DOM_ZERO, DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },
    { "LABEL",  REC_KIND_LABEL,  TS_OK_LO, TS_OK_HI, DOM_ATOM, DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },
    { "RAW",    REC_KIND_RAW,    TS_OK_LO, TS_OK_HI, DOM_RAW,  DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { "RAWSYM", REC_KIND_RAWSYM, TS_OK_LO, TS_OK_HI, DOM_RAW,  DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { "SYM",    REC_KIND_SYM,    TS_OK_LO, TS_OK_HI, DOM_ATOM, DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { "INS",    -1,              TS_OK_LO, TS_OK_HI, DOM_ANY,  DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { NULL, 0, 0, 0, 0, 0, 0, 0, 0 }
};
static const RecSpec* hir_spec_ins(void){          /* 指令区间那一行（kind 不是精确值） */
    for(int i=0;REC_SPEC[i].nm;i++) if(REC_SPEC[i].kind<0) return &REC_SPEC[i];
    return NULL;
}
static int hir_spec_n(void){ int n=0; while(REC_SPEC[n].nm) n++; return n; }
static const RecSpec* hir_spec_of(int kind){
    if(kind>=REC_KIND_INS) return hir_spec_ins();   /* 索引是否越界另判（越界要给专门报文） */
    for(int i=0;REC_SPEC[i].nm;i++)
        if(REC_SPEC[i].kind==kind) return &REC_SPEC[i];
    return NULL;                                    /* 5..7 空洞，或负 kind */
}
static int hir_l1_dom(int dom,int v){
    switch(dom){
    case DOM_ZERO: return v==0;
    case DOM_ATOM: return v>=0&&v<CG.NATOM;
    case DOM_RAW:  return v>=0&&v<CG.NRAW;
    default:       return 1;                        /* DOM_ANY */
    }
}
static const char* hir_dom_desc(int dom){
    switch(dom){
    case DOM_ZERO: return "必须为 0";
    case DOM_ATOM: return "必须是 atom 下标";
    case DOM_RAW:  return "必须是 raw 下标";
    default:       return "不约束";
    }
}
static int hir_l1_check(long long r,int idx,RecDiag *dg){
    int nitab=hir_itab_n();
    int kind=rec_kind(r),a=rec_a(r),b=rec_b(r),c=rec_c(r),ts=rec_tsrc(r);
    const char *why=NULL;
    const RecSpec *sp=hir_spec_of(kind);
    if(ts==TY_SRC_NONE) why="type_src 未设置（NONE）：发射点漏标，A09 硬指标 none=0";
    else if(ts>TY_SRC_NA) why="type_src 越界（合法 1..3，4..8 非法）";
    else if(rec_pack_ts(kind,a,b,c,ts)!=r) why="打包不可逆（字段溢出 39 trit 或脏字）";
    else if(!sp) why="kind 落在保留空洞 5..7（REC_SPEC 里没有这一行）";
    else if(ts<sp->ts_lo||ts>sp->ts_hi) why="该 kind 不允许这个 type_src（REC_SPEC 的 ts 区间）";
    else if(!hir_l1_dom(sp->a_dom,a)) why="A 字段越界（REC_SPEC：见该行 a_dom）";
    else if(!hir_l1_dom(sp->b_dom,b)) why="B 字段越界（REC_SPEC：见该行 b_dom）";
    else if(!hir_l1_dom(sp->c_dom,c)) why="C 字段越界（REC_SPEC：见该行 c_dom）";
    else if(sp->kind<0){                            /* 指令区间：索引必须在 ITAB 内且名字非空 */
        int ix=kind-REC_KIND_INS;
        if(ix<0||ix>=nitab) why="指令 kind 索引超出 ITAB";
        else if(!ITAB[ix].n||!ITAB[ix].n[0]) why="指令 kind 指向空 ITAB 条目";
    }
    hir_l1_checked++;
    if(!why) return 0;
    hir_l1_fails++;
    if(!hir_l1_quiet&&hir_l1_reports<HIR_L1_MAX_REPORT){
        hir_l1_reports++;
        fprintf(stderr,"[hir_verify:L1] %s：记录#%d kind=%d a=%d b=%d c=%d ts=%d%s%s —— %s\n",
                (dg&&dg->who)?dg->who:"?",idx,kind,a,b,c,ts,
                sp? " spec=":"", sp? sp->nm:"", why);
    }
    if(dg) dg->last=why;
    return 1;
}
/* A12/A16 白盒自检（TRV_HIR_SELFTEST=1，只报不写产物）：**用例由 REC_SPEC 表生成**。
 * 逐行遍历表：每行造 1 条合法样本 + 1 条「ts=NONE」违规 + 每个非 DOM_ANY 字段各 1 条越界样本
 * （指令行额外加 1 条「索引越界」）。这样表加一行，用例自动多几条，不需要人记得补。
 * 条数由 `tests/cc_hir_spec_lock.py` 按同一张表独立重算并与这里的 n 对齐——两边不一致即红，
 * 这是「表改了校验器没改 / 校验器改了表没改」的机检口径（同源不等于同码）。
 * 另外三条不依赖表的边界样本（tsrc=4 越界 / kind=5 空洞 / kind 溢出 243 打包不可逆）保留。 */
static int hir_l1_selftest(void){
    int nitab=hir_itab_n();
    int n=0,bad=0;
    hir_l1_quiet=1;
    /* 域判据要真表项：atom 与 raw 各备一条，DOM_ATOM / DOM_RAW 的合法样本才造得出来 */
    int atom0=atom_intern("_Spec_a");
    int raw0=raw_add("  spec_raw");
    (void)atom0; (void)raw0;
#define L1_CASE(rec,want,tag) do{ int g=hir_l1_check((rec),n,NULL); n++; \
        if(g!=(want)){ bad++; fprintf(stderr,"L1_SELFTEST 不符：%s（期望 %d 实得 %d）\n",(tag),(want),g); } }while(0)
    for(int i=0;i<hir_spec_n();i++){
        const RecSpec *sp=&REC_SPEC[i];
        int kind = (sp->kind<0)? (REC_KIND_INS+0) : sp->kind;   /* 指令行取 ITAB 第 0 条 */
        int av = (sp->a_dom==DOM_RAW)? 0 : 0;                    /* 合法域内值都取 0（atom/raw 各有一条） */
        int bv = 0, cv = 0;
        char tag[96];
        /* ① 合法样本 */
        L1_CASE(rec_pack_ts(kind,av,bv,cv,TY_SRC_NA), 0, sp->nm[0]? sp->nm : "?");
        /* ② ts=NONE（A09 硬指标：任何 kind 都不许漏标） */
        snprintf(tag,sizeof tag,"%s ts=NONE 必须拒",sp->nm);
        L1_CASE(rec_pack_ts(kind,av,bv,cv,TY_SRC_NONE), 1, tag);
        /* ③ A 域越界（DOM_ANY 行没有这一项：指令的操作数不约束） */
        if(sp->a_dom!=DOM_ANY){
            int bad_a = (sp->a_dom==DOM_ZERO)? 1 : CG.NATOM;    /* ZERO→1；ATOM/RAW→等于上界即越界 */
            snprintf(tag,sizeof tag,"%s A 越界（%s）必须拒",sp->nm,hir_dom_desc(sp->a_dom));
            L1_CASE(rec_pack_ts(kind,bad_a,bv,cv,TY_SRC_NA), 1, tag);
        }
        if(sp->b_dom!=DOM_ANY){
            int bad_b = (sp->b_dom==DOM_ZERO)? 1 : CG.NATOM;
            snprintf(tag,sizeof tag,"%s B 越界（%s）必须拒",sp->nm,hir_dom_desc(sp->b_dom));
            L1_CASE(rec_pack_ts(kind,av,bad_b,cv,TY_SRC_NA), 1, tag);
        }
        if(sp->c_dom!=DOM_ANY){
            int bad_c = (sp->c_dom==DOM_ZERO)? 1 : CG.NATOM;
            snprintf(tag,sizeof tag,"%s C 越界（%s）必须拒",sp->nm,hir_dom_desc(sp->c_dom));
            L1_CASE(rec_pack_ts(kind,av,bv,bad_c,TY_SRC_NA), 1, tag);
        }
        /* ④ 指令行：索引越界 */
        if(sp->kind<0){
            snprintf(tag,sizeof tag,"%s 索引越界（nitab）必须拒",sp->nm);
            L1_CASE(rec_pack_ts(REC_KIND_INS+nitab,0,0,0,TY_SRC_NA), 1, tag);
        }
    }
    /* ⑤ 三条与表无关的边界（打包/域外的结构问题） */
    L1_CASE(rec_pack_ts(REC_KIND_INS+0,0,0,0,0)+REC_T37*4, 1, "type_src=4 越界必须拒");
    L1_CASE(rec_pack_ts(5,0,0,0,TY_SRC_NA),              1, "kind=5 保留空洞必须拒");
    L1_CASE(rec_pack_ts(243,0,0,0,0),                    1, "kind 溢出 243（打包不可逆）必须拒");
#undef L1_CASE
    hir_l1_quiet=0;
    fprintf(stderr,"HIR_L1_SELFTEST %d/%d rows=%d%s\n",n-bad,n,hir_spec_n(),bad?" FAIL":"");
    return bad;
}

static int hir_verify_record(int stage,RecDiag *dg){
    int bad=0;
    if(stage==HIR_S3_DONE) return HIR_UNIMPL;          /* 已释放：不校（调用点已由 hir_verify_stage 拦下） */
    if(stage==HIR_S2_CONCAT){                          /* 已拼接：整程序记录流 */
        for(int i=0;i<CG.NREC;i++) bad+=hir_l1_check(rec_getv(i),i,dg);
    } else if(stage==HIR_S1_FN||stage==HIR_S1_ORD){     /* 已封块：活块（FBLOCKS 残留 + BLOCKS）+ 未封尾巴 */
        int nl=hir_live_n();
        for(int b=0;b<nl;b++){
            const RecBlock *blk=hir_live_at(b);
            if(!blk) continue;
            for(int i=0;i<blk->nrec;i++) bad+=hir_l1_check(blk->recs[i],i,dg);
        }
        for(int i=0;i<CG.NREC;i++) bad+=hir_l1_check(rec_getv(i),i,dg);
    } else {                                           /* S0：只有当前流 */
        for(int i=0;i<CG.NREC;i++) bad+=hir_l1_check(rec_getv(i),i,dg);
    }
    return bad? HIR_REJECT : HIR_CLOSED;
}
/* 层 2：函数级 / 整程序级（标签可解析、帧内偏移、调用签名）。A13 实现；当前 HIR_UNIMPL */
/* 层 2（A13）：函数级 / 整程序级。三件事，都要数据流或帧上下文，层 1 做不了：
 *  ① 帧内偏移下界：函数块 frame>0 时，以 s0 为基的 load/store 偏移不得低于 -frame（局部槽越界）。
 *     **只查下界**——正偏移可能是 caller 帧里的实参区，不是本帧的槽，查上界会全线误报。
 *  ② 标签定义唯一：同一 atom 不得有两条 LABEL 记录（整程序级）。
 *  ③ 本地标签可解析：分支 / `JAL` 引用的 atom 若名字以 `_L` 开头（relabel 生成的本地标签），
 *     必须有对应 LABEL 记录；外部符号（`main` / `__str_*` / 导入函数）不在本地标签域，跳过。
 * 帧大小未知（`frame<=0`：中途失败、`_start` 合成块）→ 该块跳过 ① 并记 **PARTIAL**，不是 REJECT。 */
#define HIR_L2_MAX_REPORT 8
static int hir_l2_reports, hir_l2_fails, hir_l2_skipped, hir_l2_noframe, hir_l2_quiet;

static int rec_is_load(const char*n);      /* 定义在记录还原段（后面）；层 2 先用 */
static int rec_is_store(const char*n);

static const char* hir_l2_name(long long r){
    int kind=rec_kind(r);
    if(kind<REC_KIND_INS) return NULL;
    int ix=kind-REC_KIND_INS, nitab=hir_itab_n();
    if(ix<0||ix>=nitab||!ITAB[ix].n) return NULL;
    return ITAB[ix].n;
}
static void hir_l2_report(RecDiag *dg,int idx,const char *why,long long r){
    hir_l2_fails++;
    if(!hir_l2_quiet&&hir_l2_reports<HIR_L2_MAX_REPORT){
        hir_l2_reports++;
        fprintf(stderr,"[hir_verify:L2] %s：记录#%d kind=%d a=%d b=%d c=%d —— %s\n",
                (dg&&dg->who)?dg->who:"?",idx,rec_kind(r),rec_a(r),rec_b(r),rec_c(r),why);
    }
    if(dg) dg->last=why;
}
/* 帧内偏移（A15 按 isfn 与 frame 分流；**frame==0 不再是「一律 PARTIAL」**）：
 *   isfn=0（普通块：_start / TRVO 导入体 / 全局数据块）→ 不适用，**连 PARTIAL 都不记**
 *          （旧实现按 `frame<=0` 一律记 PARTIAL，于是每个程序都被 _start 块白记一次 PARTIAL）；
 *   isfn=1 且 frame>0 → 查下界；
 *   isfn=1 且 frame==0 → 「帧大小未算出」（gen_func 中途失败或复位后未算），记 PARTIAL 不判 REJECT；
 *   isfn=1 且 frame=-1 → 该函数 need_frame 为假、本无栈帧，跳过偏移校验（合法态，不是 PARTIAL）。 */
static int hir_l2_frame(long long r,int idx,const RecBlock *blk,RecDiag *dg){
    const char *n=hir_l2_name(r);
    if(!n) return 0;
    if(!blk->isfn) return 0;                         /* 普通块：无帧语义 */
    int ix=rec_kind(r)-REC_KIND_INS;
    int is_ls=(ITAB[ix].fmt==1&&rec_is_load(n))||(ITAB[ix].fmt==2&&rec_is_store(n));
    if(!is_ls) return 0;
    if(rec_b(r)/243!=FP) return 0;                   /* 只查 s0 相对 */
    if(blk->frame<0){ hir_l2_noframe++; return 0; }   /* 本函数无栈帧（need_frame=0）：合法态 */
    if(blk->frame==0){ hir_l2_skipped++; return 0; }  /* 帧大小未算出：跳过，记 PARTIAL */
    /* F3-b 第一片（⑦ 的 F1–F3）：帧内访问的**可证明区间**检查。
     * 帧坐标：s0 = sp + 18（prologue：sp[0]=old fp、sp[9]=ra、ADDI s0,sp,18）。
     * 本帧可寻址范围 = [s0-18, s0+frame-18)：负偏移只到 -18（prologue 的 old fp / ra 槽），
     * 正偏移最高到 frame-18（frame 从 sp 起算，含最底 18 tryte 的写回区）。
     * 判据（只对 s0 相对 load/store，宽度按指令名取）：
     *   imm < -18                    → 越过帧底（局部槽越界）
     *   imm + w > frame - 18         → 访问末端越过帧顶（宽度端点越界）
     * 宽度：LB/LBU/SB=1、LH/LHU/SH=2、LW4/SW4=4、LW/SW=9；JALR 不是访存，跳过。
     * 实测（F1/F2：自举 90,318 条 + 77 文件语料 6,150 条 s0 相对访存）：零越界，全部通过。 */
    int imm=rec_a(r)-REC_BIAS;
    int w=9;
    if(!strcmp(n,"LB")||!strcmp(n,"LBU")||!strcmp(n,"SB")) w=1;
    else if(!strcmp(n,"LH")||!strcmp(n,"LHU")||!strcmp(n,"SH")) w=2;
    else if(!strcmp(n,"LW4")||!strcmp(n,"SW4")) w=4;
    else if(strcmp(n,"LW")&&strcmp(n,"SW")) return 0;  /* JALR 等非访存：不按宽度查 */
    if(imm < -18){ hir_l2_report(dg,idx,"s0 相对偏移低于帧底（局部槽越界）",r); return 1; }
    if(imm + w > blk->frame - 18){ hir_l2_report(dg,idx,"s0 相对访问越过帧顶（宽度端点越界）",r); return 1; }
    return 0;
}
/* ---- 层 3（O-1c / G-MEM-4 / H-8）：冲突访问检测的窄口径**报告器** ----
 * 定位（2026-12-11 用户裁决，写死在这里防跑偏）：**优化线索报告器，不是门禁杀手**。
 *
 *  ① **永不 REJECT**。C 允许两个指针指向同一对象；同偏移 store→load 只是冗余（`x=1; y=x;`），
 *     两写也只是重赋值。没有全程序指向分析就**永远证明不了「无别名」**——「证明无别名才 REJECT」
 *     本身是悖论，一旦 REJECT 必定打红合法程序。所以层 3 只累加计数 + 打印线索，
 *     **不参与 hir_verify_stage 的 worst，不改变任何返回状态**。
 *  ② 只查 store→store / store→load，同 base、同静态偏移、**同宽度**。跨宽度只计数
 *     （三进制下截断与高位处理使静态判定极易误伤）；宽档未定（LW4 / SW4）跳过。
 *  ③ **动态地址必须闭嘴**：base 不是 s0/sp 一律跳过（`sp + r1` 这类运行时算出的地址，
 *     静态分析没有发言权）。偏移绝对值超限也跳过——防止 atom id 被当成偏移。
 *  ④ **不用 type_src 做冲突判定**，只用它做跳过：TEMP 是编译器合成节点，偏移语义不可信。
 *  ⑤ 中间有 CALL / FENCE / 原子 / SYSTEM（陷阱）/ 任何结构记录（标签、RAW 回退行、符号）
 *     → 配对作废（控制流可跳入，或那条 RAW 里可能藏着任意指令）。
 *
 * 开关：`TRV_VERIFY_L3`，**默认关闭**。误报率在见到全量数据前是未知数（可能 0 也可能 80%），
 * 绝不能在这个节点上进 strict 门禁，否则所有端到端套件瞬间被打红。 */
#define HIR_L3_MAX_REPORT 8
#define HIR_L3_OFF_LIMIT 1000000
static int hir_l3_ss, hir_l3_sl, hir_l3_wide;
static int hir_l3_skip_dyn, hir_l3_skip_tmp, hir_l3_skip_w, hir_l3_reports;
static int hir_l3_quiet = 0, hir_l3_on = -1, hir_l3_verbose = 0;

/* 宽度档。**必须按 op 分家**：`fu==3` 在 load 里是 LBU（无符号 1 字节，宽度确定），
 * 在 store 里是 SW4（宽档未定）——同 funct 不同语义，合并查表就会把 1 字节读与 4 字节写
 * 当成同宽（「格式相同 ≠ 语义相同」第四例）。 */
static int hir_l3_width(const InstDef *d){
    if(d->op==O_LOAD){
        if(d->fu==0||d->fu==3) return 1;     /* LB / LBU */
        if(d->fu==1||d->fu==4) return 2;     /* LH / LHU */
        if(d->fu==2)           return 4;     /* LW */
        return 0;                             /* LW4：宽档未定 */
    }
    if(d->op==O_STORE){
        if(d->fu==0) return 1;                /* SB */
        if(d->fu==1) return 2;                /* SH */
        if(d->fu==2) return 4;                /* SW */
        return 0;                             /* SW4：宽档未定 */
    }
    return 0;
}
static void hir_l3_report(int idx,const char *what,int base,int off,int w){
    if(hir_l3_quiet||!hir_l3_verbose||hir_l3_reports>=HIR_L3_MAX_REPORT) return;
    hir_l3_reports++;
    fprintf(stderr,"[hir_verify:L3] 记录#%d %s：%s%+d 宽 %d —— 冗余访存线索（**不是错误**，仅供优化参考）\n",
            idx,what,(base==FP)?"s0":"sp",off,w);
}
/* 返回值只是「本块命中条数」，**不进 bad、不进 worst**：层 3 对产物绝对宽容。 */
static int hir_l3_scan_block(const RecBlock *blk){
    if(hir_l3_on<0){
        hir_l3_on      = getenv("TRV_VERIFY_L3")? 1 : 0;
        /* 明细绑 `TRV_VERIFY_REPORT` 而不是 `TRV_VERIFY_L3`：后者是「开扫描」，
         * 若它也打印，线索行会混进编译器诊断流，而套件对诊断做逐字节比对
         * （实测把 multi_error 契约的「首条诊断逐字节不变」打红 2 项）。 */
        hir_l3_verbose = getenv("TRV_VERIFY_REPORT")? 1 : 0;
    }
    if(!hir_l3_on||!blk||!blk->recs) return 0;
    int have=0, off=0, w=0, base=0, found=0;
    for(int i=0;i<blk->nrec;i++){
        long long r=blk->recs[i];
        int kind=rec_kind(r);
        if(kind<REC_KIND_INS){
            if(kind!=REC_KIND_EMPTY) have=0;      /* 标签 / RAW / RAWSYM / SYM：控制流可跳入 */
            continue;
        }
        int ix=kind-REC_KIND_INS, nitab=hir_itab_n();
        if(ix<0||ix>=nitab){ have=0; continue; }
        const InstDef *d=&ITAB[ix];
        if(d->op==O_JAL||d->op==O_JALR||d->op==O_FENCE||d->op==O_ATOMIC||d->op==O_SYSTEM){
            have=0; continue;                      /* 调用 / 屏障 / 原子 / 陷阱：内存序被判据打断 */
        }
        int isld=(d->fmt==1 && rec_is_load(d->n));
        int isst=(d->fmt==2 && rec_is_store(d->n));
        if(!isld&&!isst) continue;                 /* 普通算术不改变内存配对 */
        int wd=hir_l3_width(d);
        if(!wd){ hir_l3_skip_w++; continue; }
        if(rec_tsrc(r)==TY_SRC_TEMP){ hir_l3_skip_tmp++; continue; }
        int b=rec_b(r)/243;                        /* b1 = base 寄存器 */
        if(b!=FP&&b!=SP){ hir_l3_skip_dyn++; continue; }
        int o=rec_a(r)-REC_BIAS;
        if(o<-HIR_L3_OFF_LIMIT||o>HIR_L3_OFF_LIMIT){ hir_l3_skip_dyn++; continue; }
        if(have&&base==b&&off==o){
            if(w==wd){
                if(isst){ hir_l3_ss++; found++; hir_l3_report(i,"store→store 同偏移同宽",b,o,wd); }
                else    { hir_l3_sl++; found++; hir_l3_report(i,"store→load 同偏移同宽",b,o,wd); }
            } else hir_l3_wide++;                  /* 跨宽度：只计数，不判定 */
        }
        if(isst){ have=1; off=o; w=wd; base=b; }   /* load 不更新「上一处写」 */
    }
    return found;
}

/* 层 3 白盒自检（TRV_HIR_L3_SELFTEST=1）：矩阵 12 例，覆盖「该报 / 不该报 / 该跳过」三面。
 * 注意 `*p = *p + 1` 必须**不报**——它是 load→store（读后写），层 3 只配 store→(store|load)；
 * 而 `x=1; y=x;` 会报，因为那确实是冗余写，报出来是**线索**不是错误（所以永不 REJECT）。 */
static void hir_l3_case(long long *R,int k,int *d_ss,int *d_sl,int *d_wide,int *d_dyn,int *d_tmp){
    RecBlock blk;
    blk.recs=R; blk.nrec=k; blk.frame=0; blk.isfn=1;
    int s1=hir_l3_ss,s2=hir_l3_sl,s3=hir_l3_wide;
    int s4=hir_l3_skip_dyn,s5=hir_l3_skip_tmp;
    (void)hir_l3_scan_block(&blk);
    *d_ss=hir_l3_ss-s1; *d_sl=hir_l3_sl-s2; *d_wide=hir_l3_wide-s3;
    *d_dyn=hir_l3_skip_dyn-s4; *d_tmp=hir_l3_skip_tmp-s5;
}
static int hir_l3_selftest(void){
    int n=0,bad=0,ss=0,sl=0,wd=0,dy=0,tp=0;
    int nitab=hir_itab_n();
    int lw=-1,sw=-1,lb=-1,jal=-1,addi=-1;
    for(int i=0;i<nitab;i++){             /* 按 op/funct 定位，不按名字——不占 strcmp 通道 */
        if(lw<0  &&ITAB[i].op==O_LOAD  &&ITAB[i].fu==2) lw=i;
        if(sw<0  &&ITAB[i].op==O_STORE &&ITAB[i].fu==2) sw=i;
        if(lb<0  &&ITAB[i].op==O_LOAD  &&ITAB[i].fu==0) lb=i;
        if(jal<0 &&ITAB[i].op==O_JAL)                    jal=i;
        if(addi<0&&ITAB[i].op==O_OPIMM &&ITAB[i].fu==0) addi=i;
    }
    if(lw<0||sw<0||lb<0||jal<0||addi<0){
        fprintf(stderr,"L3_SELFTEST FAIL：ITAB 里找不到 LW/SW/LB/JAL/ADDI（索引 %d/%d/%d/%d/%d）\n",
                lw,sw,lb,jal,addi);
        return 1;
    }
    int s_on=hir_l3_on, s_q=hir_l3_quiet;
    hir_l3_on=1; hir_l3_quiet=1;          /* 自检必须绕过开关，但保持静默 */
    {
    long long R[4];
#define L3R(ix,off,base,ts) rec_pack_ts(REC_KIND_INS+(ix),(off)+REC_BIAS,rec_bpack(1,base),0,ts)
#define L3_ONE(tag,want_ss,want_sl,want_wd,want_dy,want_tp)                     \
    hir_l3_case(R,k,&ss,&sl,&wd,&dy,&tp); n++;                                 \
    if(ss!=want_ss||sl!=want_sl||wd!=want_wd||dy!=want_dy||tp!=want_tp){        \
        bad++;                                                                 \
        fprintf(stderr,"L3_SELFTEST 不符：%s（ss=%d sl=%d wide=%d dyn=%d tmp=%d，期望 %d/%d/%d/%d/%d）\n", \
                tag,ss,sl,wd,dy,tp,want_ss,want_sl,want_wd,want_dy,want_tp);   \
    }
    int k;

    /* ① 同偏移同宽的两次写：冗余写，报（ss=1） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("store→store 同偏移同宽", 1,0,0,0,0)
    /* ② 写后立刻读同位置：冗余写，报（sl=1）——`x=1; y=x;` 的真实形态 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(lw,8,FP,TY_SRC_ADT);
    L3_ONE("store→load 同偏移同宽", 0,1,0,0,0)
    /* ③ **`*p = *p + 1` 必须不报**：读后写，前驱是 load 不是 store */
    k=0; R[k++]=L3R(lw,8,FP,TY_SRC_ADT); R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("读后写（*p = *p + 1）", 0,0,0,0,0)
    /* ④ 偏移不同：不报 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(lw,12,FP,TY_SRC_ADT);
    L3_ONE("偏移不同", 0,0,0,0,0)
    /* ⑤ 同偏移跨宽度：**只计数不判定**（4 字节写 / 1 字节读） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(lb,8,FP,TY_SRC_ADT);
    L3_ONE("同偏移跨宽度只计数", 0,0,1,0,0)
    /* ⑥ 中间有调用：配对作废 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(jal,0,FP,TY_SRC_NA); R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("中间有 JAL 调用", 0,0,0,0,0)
    /* ⑦ 中间有标签边界：配对作废（控制流可跳入） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=rec_pack_ts(REC_KIND_LABEL,7,0,0,TY_SRC_NA);
    R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("中间有标签边界", 0,0,0,0,0)
    /* ⑧ 动态地址（base=a0，非 s0/sp）：**必须闭嘴**，记 skip_dyn */
    k=0; R[k++]=L3R(sw,8,10,TY_SRC_ADT); R[k++]=L3R(sw,8,10,TY_SRC_ADT);
    L3_ONE("动态地址 base=a0 跳过", 0,0,0,2,0)
    /* ⑨ TEMP 记录：跳过（编译器合成节点，偏移不可信） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_TEMP); R[k++]=L3R(sw,8,FP,TY_SRC_TEMP);
    L3_ONE("TEMP 记录跳过", 0,0,0,0,2)
    /* ⑩ sp 相对也是静态帧偏移：报 */
    k=0; R[k++]=L3R(sw,8,SP,TY_SRC_ADT); R[k++]=L3R(sw,8,SP,TY_SRC_ADT);
    L3_ONE("sp 相对同偏移同宽", 1,0,0,0,0)
    /* ⑪ 只有一条写：无前驱，不报 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("单条 store 无前驱", 0,0,0,0,0)
    /* ⑫ 中间是普通算术：**不打断**配对（只有调用/屏障/结构记录才打断） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(addi,1,FP,TY_SRC_NA);
    R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("中间有 ADDI 不打断", 1,0,0,0,0)
#undef L3_ONE
#undef L3R
    }
    hir_l3_on=s_on; hir_l3_quiet=s_q;
    printf("HIR_L3_SELFTEST %s %d/%d\n",bad?"FAIL":"OK",n-bad,n);
    return bad;
}

static int hir_l2_labels(RecDiag *dg){
    int natom=CG.NATOM, bad=0;
    if(!CG.RECF_SLABS||natom<=0) return 0;
    unsigned char *def=calloc((size_t)natom,1);
    if(!def) return 0;
    for(int i=0;i<CG.NREC;i++){
        long long r=rec_getv(i);
        if(rec_kind(r)!=REC_KIND_LABEL) continue;
        int a=rec_a(r);
        if(a<0||a>=natom) continue;                   /* 域外已被层 1 拦下 */
        if(def[a]){ hir_l2_report(dg,i,"同一标签被定义两次",r); bad++; }
        def[a]=1;
    }
    for(int i=0;i<CG.NREC;i++){
        long long r=rec_getv(i);
        const char *n=hir_l2_name(r);
        if(!n) continue;
        int ix=rec_kind(r)-REC_KIND_INS;
        int is_ref=(ITAB[ix].fmt==2&&!rec_is_store(n))||!strcmp(n,"JAL");
        if(!is_ref) continue;
        int a=rec_a(r);
        if(a<0||a>=natom) continue;
        const char *nm=atom_name(a);
        if(!nm||strncmp(nm,"_L",2)) continue;          /* 非本地标签域 */
        if(!def[a]){ hir_l2_report(dg,i,"本地标签被引用但未定义",r); bad++; }
    }
    free(def);
    return bad;
}
/* 层 2 按阶段分流（A15）。判据来源是**阶段常量**，不是块里的 frame 字段——S1 的两个子类走不同分支：
 *   S0        → 无块对象，层 2 显式不适用（返回 CLOSED，且不做任何块级动作）；
 *   S1_FN     → 函数块视图：帧内偏移（isfn 块按 frame 分流）；
 *   S1_ORD    → 普通块 + 已平移函数块混编视图：同一套帧内偏移判据，isfn 位逐个块决定跑不跑；
 *   S2        → 整程序：标签定义唯一 + 本地标签可解析（块已释放，块级层 2 已不可能）；
 *   S3        → 已释放：不校验（返回 UNIMPL，绝不返回 CLOSED —— 对已释放对象说「通过」就是假绿）。 */
static int hir_verify_function(int stage,RecDiag *dg){
    int bad=0, sk0=hir_l2_skipped;
    if(stage==HIR_S3_DONE) return HIR_UNIMPL;
    if(stage==HIR_S1_FN||stage==HIR_S1_ORD){
        int nl=hir_live_n();
        for(int b=0;b<nl;b++){
            const RecBlock *blk=hir_live_at(b);
            if(!blk) continue;
            /* 块级结构判据（每块一次，不逐记录刷屏）：**普通块不得带帧**。
             * 判据顺序必须是先 isfn 后 frame ——反过来的「frame>0 就不是普通块」会把
             * rec_block_append_fblocks 平移进 BLOCKS 的函数块全部打红（那些块 frame 正是 >0）。
             * 合法性依据：`rec_block_end` 恒写 frame=0 且 isfn=0，两者是同一个动作写下的，
             * 所以「isfn=0 却 frame!=0」只可能来自有人手工构造块或改了封块路径。 */
            if(!blk->isfn && blk->frame!=0){
                hir_l2_report(dg,0,"普通块带了栈帧（rec_block_end 恒写 frame=0/isfn=0）",blk->recs?blk->recs[0]:0);
                bad++;
                continue;
            }
            for(int i=0;i<blk->nrec;i++) bad+=hir_l2_frame(blk->recs[i],i,blk,dg);
        }
    } else if(stage==HIR_S2_CONCAT){
        bad+=hir_l2_labels(dg);
    }
    if(bad) return HIR_REJECT;
    return (hir_l2_skipped>sk0)? HIR_PARTIAL : HIR_CLOSED;
}

/* A13 白盒自检：层 2 的两类判据各给合法 / 违规样本。没有它，「层 2 全绿」只说明没跑过坏样本。 */
static int hir_l2_selftest(void){
    int n=0,bad=0;
    hir_l2_quiet=1;
    int nitab=hir_itab_n();
    int lw=-1,beq=-1;
    for(int i=0;i<nitab;i++){
        if(!strcmp(ITAB[i].n,"LW")) lw=i;
        if(!strcmp(ITAB[i].n,"BEQ")) beq=i;
    }
    /* ① 帧区间（F3-b 第一片：双边 [s0-18, s0+frame-18) + 访问宽度端点）。
     * 函数块 frame=64 → s0 相对合法范围 [-18, 46)；w=9 的 LW 要求 imm∈[-18, 37]，
     * 1 字节 LB 要求 imm∈[-18, 45]。负偏移 -18..-1 是 prologue 保存区（old fp / ra）。 */
    {
        RecBlock blk; blk.recs=NULL; blk.nrec=0; blk.frame=64; blk.isfn=1;
        int lb=-1;
        for(int i=0;i<nitab;i++) if(!strcmp(ITAB[i].n,"LB")) lb=i;
        struct { int op; int imm; int want; const char *tag; } t[]={
            { lw, -18, 0, "LW -18(s0) 恰在保存区底 合法" },
            { lw, -19, 1, "LW -19(s0) 越过帧底 非法" },
            { lw,  37, 0, "LW +37(s0) 末端 46 恰在帧顶 合法" },
            { lw,  38, 1, "LW +38(s0) 末端 47 越过帧顶 非法" },
            { lb,  45, 0, "LB +45(s0) 末端 46 恰在帧顶 合法" },
            { lb,  46, 1, "LB +46(s0) 末端 47 越过帧顶 非法" },
            { lw,   8, 0, "LW +8(s0) 帧内 合法" },
        };
        for(int i=0;i<7;i++){
            long long r=rec_pack_ts(REC_KIND_INS+t[i].op,t[i].imm+REC_BIAS,rec_bpack(1,FP),0,TY_SRC_NA);
            int got=hir_l2_frame(r,i,&blk,NULL);
            n++; if(got!=t[i].want){ bad++; fprintf(stderr,"L2_SELFTEST 不符：%s（期望 %d 实得 %d）\n",t[i].tag,t[i].want,got); }
        }
    }
    /* ①b A15：isfn × frame 的四种组合必须走四路（这里只验「不对普通块跑层 2」与「frame=0 不判违规」） */
    {
        long long bad_ls=rec_pack_ts(REC_KIND_INS+lw,-999+REC_BIAS,rec_bpack(1,FP),0,TY_SRC_NA);
        RecBlock ord; ord.recs=NULL; ord.nrec=0; ord.frame=0; ord.isfn=0;
        int s0=hir_l2_skipped;
        n++; if(hir_l2_frame(bad_ls,0,&ord,NULL))
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：普通块（isfn=0, frame=0）被跑了帧内偏移校验\n"); }
        n++; if(hir_l2_skipped!=s0)
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：普通块被记成 PARTIAL（frame=0 不是违规判据，也不是「未知」）\n"); }
        RecBlock unk; unk.recs=NULL; unk.nrec=0; unk.frame=0; unk.isfn=1;   /* 函数块但帧大小未算出 */
        n++; if(hir_l2_frame(bad_ls,0,&unk,NULL))
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：frame=0 的函数块被判 REJECT（应 PARTIAL）\n"); }
        n++; if(hir_l2_skipped==s0)
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：frame=0 的函数块没记 PARTIAL\n"); }
        RecBlock nf; nf.recs=NULL; nf.nrec=0; nf.frame=-1; nf.isfn=1;      /* 函数本身无栈帧（need_frame=0） */
        int nof=hir_l2_noframe;
        n++; if(hir_l2_frame(bad_ls,0,&nf,NULL))
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：无栈帧函数（frame=-1）被判 REJECT\n"); }
        n++; if(hir_l2_noframe==nof)
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：无栈帧函数没被记入 noframe 统计\n"); }
    }
    /* ② 标签唯一 / 本地标签可解析（临时占用 RECF slab 视图，事后还原） */
    if(!CG.RECF_SLABS&&CG.NREC==0){
        int a1=atom_intern("_Lsel_a"), a2=atom_intern("_Lsel_b"), a3=atom_intern("_Lsel_missing");
        long long **save_rf=CG.RECF_SLABS; int save_ns=CG.NRECF_SLABS, save_n=CG.NREC;
        long long R[8]; long long *rv[1]={R}; int k;
        /* 合法：a1 定义，分支到已定义的 a2 */
        k=0;
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a1,0,0,TY_SRC_NA);
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a2,0,0,TY_SRC_NA);
        R[k++]=rec_pack_ts(REC_KIND_INS+beq,a2,rec_bpack(1,2),0,TY_SRC_NA);
        CG.RECF_SLABS=rv; CG.NRECF_SLABS=1; CG.NREC=k;
        n++; if(hir_l2_labels(NULL)){ bad++; fprintf(stderr,"L2_SELFTEST 不符：合法标签集被判违规\n"); }
        /* 违规 1：同一标签定义两次 */
        k=0;
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a1,0,0,TY_SRC_NA);
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a1,0,0,TY_SRC_NA);
        CG.NREC=k;
        n++; if(!hir_l2_labels(NULL)){ bad++; fprintf(stderr,"L2_SELFTEST 不符：重复标签未被拒\n"); }
        /* 违规 2：_L 开头的本地标签被引用但未定义 */
        k=0;
        R[k++]=rec_pack_ts(REC_KIND_INS+beq,a3,rec_bpack(1,2),0,TY_SRC_NA);
        CG.NREC=k;
        n++; if(!hir_l2_labels(NULL)){ bad++; fprintf(stderr,"L2_SELFTEST 不符：悬空本地标签未被拒\n"); }
        CG.RECF_SLABS=save_rf; CG.NRECF_SLABS=save_ns; CG.NREC=save_n;
    }
    hir_l2_quiet=0;
    fprintf(stderr,"HIR_L2_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* 对象归属检查：S1 传进来的块必须真在当前活块表里——已释放的块指针、野指针、别人的块，一律拒。
 * 这是「对象参数」的全部用途：不靠调用方口头保证，靠指针对得上。A15 起口径是**活块视图**
 * （FBLOCKS 残留 + BLOCKS），否则 S1_FN 阶段合法的对象会被判成野指针。 */
static int hir_ptr_in_blocks(const RecBlock *o){
    int nl=hir_live_n();
    for(int b=0;b<nl;b++) if(hir_live_at(b)==o) return 1;
    return 0;
}
static int hir_verify_stage(const RecBlock *obj,int want,RecDiag *dg){
    const char *vm=getenv("TRV_VERIFY");
    int strict = (vm && !strcmp(vm,"strict"));
    const char *who = (dg&&dg->who)? dg->who : "?";
    int got=hir_stage_of();
    int bad_stage = (got!=want);
    /* 对象校验：S1a/S1b 必须给块且块在活块表内；S0/S2 是整流/整表，不该给块；S3 一个对象都没有。 */
    if(want==HIR_S3_DONE){
        bad_stage = -3;        /* 请求对已释放对象校验：契约本身违规（会 UAF），不是「阶段不符」 */
    } else if(!bad_stage){
        int want_blk = (want==HIR_S1_FN||want==HIR_S1_ORD);
        if(want_blk && obj && !hir_ptr_in_blocks(obj)) bad_stage = -1;
        if(!want_blk && obj) bad_stage = -2;
    }
    if(bad_stage){
        HIRV.stage_bad++;
        if(dg) dg->stage_bad++;
        if(!hir_stage_quiet)
        fprintf(stderr,"[hir_verify] %s：%s（期望 %s，实际 %s）——调用点契约与对象状态不一致\n",
                who, bad_stage==-1? "对象不在活块表（已释放或野指针）":
                     bad_stage==-2? "该阶段不该给块对象":
                     bad_stage==-3? "S3 已编码/已释放，不允许校验" : "阶段不符",
                hir_stage_name(want),hir_stage_name(got));
        if(dg) dg->last="stage";
        if(strict) exit(4);
        return HIR_REJECT;
    }
    /* 层 1（逐记录）在 S0/S1/S2 都适用；层 2 只在已封块 / 已拼接时适用（S0 没有块可校） */
    int v1=hir_verify_record(got,dg);
    int v2=(got==HIR_S0_OPEN)? HIR_CLOSED : hir_verify_function(got,dg);
    int worst=(v1>v2)? v1 : v2;
    if(worst==HIR_UNIMPL)      HIRV.unimpl++;
    else if(worst==HIR_PARTIAL) HIRV.partial++;
    else if(worst==HIR_REJECT){ HIRV.reject++; if(dg) dg->last="record"; }
    else                        HIRV.pass++;
    if(worst==HIR_REJECT && strict) exit(4);
    return worst;
}
static void hir_verify_report(void){
    if(!getenv("TRV_VERIFY_REPORT")) return;
    int nm=0; while(MUTATOR_REGISTRY[nm].fn) nm++;   /* 登记表与钩子调用同源统计 */
    fprintf(stderr,"HIRV calls=%d pass=%d unimpl=%d partial=%d reject=%d stage_bad=%d mutators=%d"
            " l1recs=%d l2noframe=%d l3on=%d l3ss=%d l3sl=%d l3wide=%d l3skip=%d/%d/%d declmix=%d gcl=%d\n",
            HIRV.pass+HIRV.unimpl+HIRV.partial+HIRV.reject+HIRV.stage_bad,
            HIRV.pass,HIRV.unimpl,HIRV.partial,HIRV.reject,HIRV.stage_bad,nm,
            hir_l1_checked,hir_l2_noframe,hir_l3_on<0?0:hir_l3_on,
            hir_l3_ss,hir_l3_sl,hir_l3_wide,hir_l3_skip_tmp,hir_l3_skip_dyn,hir_l3_skip_w,
            declmix_partial,gcl_lowered);
}
/* G-M3-1：优化 Pass 插入点（rec_concat_blocks 之后、rec_finalize 之前）。
 * M3 当前无启用的优化 Pass，链为空；但空链也必须显式存在，且前后各过一遍独立校验：
 *   pre  = 整程序 S2-CONCAT 记录流（层 1 + 跨块层 2）必须 CLOSED，否则不进入 Pass；
 *   pass = 未来的记录级 Pass 在此串联（不得经 rec_text；新增 Pass 前先过 G-M3-1 自噬）；
 *   post = Pass 后同阶段再校一遍，非 CLOSED 即拒绝并中止编译（非 strict 也返回 1，不写产物）。
 * 空链时两次校验都只读不改，产物与无插入点逐字节相同。 */
static void hir_pass_chain(void){
    /* G-M3-1 PASS-CHAIN（M3 无启用优化 Pass；首个 Pass 接入时保持前后独立校验） */
}
static int hir_pass_gate(void){
    int pre = hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_PRE);
    if(pre != HIR_CLOSED){
        fprintf(stderr, "trirv_cc: HIR pass-chain pre-check failed（S2-CONCAT 记录流不合法）\n");
        return 0;
    }
    hir_pass_chain();
    int post = hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_POST);
    if(post != HIR_CLOSED){
        fprintf(stderr, "trirv_cc: HIR pass-chain post-check failed（优化 Pass 弄坏了记录流）\n");
        return 0;
    }
    return 1;
}


/* A15 白盒自检：阶段判定的**四类负例**（H-9「违反检测」列要求的三种 + S3 一种）。
 * 做法是伪造 CG 状态（自检在 cx_init 之后、编译开始之前跑，CG 尚空），验完复原。
 *   N1 对 S0 跑块级校验 → 必须 REJECT（块还不存在，跑块级校验就是自欺）
 *   N2 对普通块跑层 2 帧检查 → 必须不跑、且不记 PARTIAL（frame=0 不是违规判据）
 *   N3 对 S2 跑块级层 2（给块对象）→ 必须 REJECT（块表已释放，拿块指针就是 UAF 入口）
 *   N4 对 S3 跑任何校验 → 必须 REJECT（对象已释放，说「通过」就是假绿）
 * 另有五档阶段判定的正向核对（S0/S1a/S1b/S2/S3 各一次）。 */
static int hir_stage_selftest(void){
    int n=0, bad=0;
    RecDiag dg;
    long long **s_rf=CG.RECF_SLABS; int s_ns=CG.NRECF_SLABS; int s_n=CG.NREC;
    RecBlock *s_bl=CG.BLOCKS; int s_nb=CG.NBLOCKS, s_cb=CG.CAPBLOCKS;
    RecBlock *s_fb=CG.FBLOCKS; int s_nfb=CG.NFBLOCKS;
    int s_freed=CG.HIR_FREED;
    int l1q=hir_l1_quiet, l2q=hir_l2_quiet, stq=HIRV.stage_bad;
    hir_l1_quiet=1; hir_l2_quiet=1; hir_stage_quiet=1;

    int nitab=hir_itab_n(), lw=-1, beq=-1;
    for(int i=0;i<nitab;i++){
        if(!strcmp(ITAB[i].n,"LW")) lw=i;
        if(!strcmp(ITAB[i].n,"BEQ")) beq=i;
    }
    long long r_beq=rec_pack_ts(REC_KIND_INS+beq,0,rec_bpack(1,2),0,TY_SRC_NA);
    long long r_lw =rec_pack_ts(REC_KIND_INS+lw,-999+REC_BIAS,rec_bpack(1,FP),0,TY_SRC_NA);

#define STAGE_CASE(cond,tag) do{ n++; if(!(cond)){ bad++; fprintf(stderr,"STAGE_SELFTEST 不符：%s\n",tag);} }while(0)
    /* ---- 五档阶段判定 ---- */
    CG.RECF_SLABS=NULL; CG.NRECF_SLABS=0; CG.NREC=0; CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.CAPBLOCKS=0;
    CG.FBLOCKS=NULL; CG.NFBLOCKS=0; CG.HIR_FREED=0;
    STAGE_CASE(hir_stage_of()==HIR_S0_OPEN, "空 CG 应判 S0-OPEN");
    { RecBlock fb1; fb1.recs=&r_beq; fb1.nrec=1; fb1.frame=16; fb1.isfn=1;
      CG.FBLOCKS=&fb1; CG.NFBLOCKS=1;
      STAGE_CASE(hir_stage_of()==HIR_S1_FN, "只有函数块（BLOCKS 空）应判 S1a-FN");
      /* ---- N1：对 S0 跑块级校验的等价形态——阶段不符必须拒 ---- */
      dg.who="stage_selftest"; dg.stage_bad=0; dg.last=NULL;
      STAGE_CASE(hir_verify_stage(&fb1,HIR_S0_OPEN,&dg)==HIR_REJECT,
                 "S1a 对象上声明 S0 阶段必须 REJECT（阶段不符不许放行）");
      /* S1a 自身必须过：层 1 + 层 2（BEQ 不是访存，帧检查不适用，不记 PARTIAL） */
      dg.stage_bad=0;
      STAGE_CASE(hir_verify_stage(&fb1,HIR_S1_FN,&dg)==HIR_CLOSED,
                 "S1a 函数块（合法记录）应 CLOSED");
      STAGE_CASE(dg.stage_bad==0, "S1a 校验不应产生 stage_bad");
      /* N2：同一帧检查口径下，普通块（isfn=0, frame=0）不得被判违规 */
      { RecBlock ob; ob.recs=&r_lw; ob.nrec=1; ob.frame=0; ob.isfn=0;
        CG.FBLOCKS=NULL; CG.NFBLOCKS=0; CG.BLOCKS=&ob; CG.NBLOCKS=1;
        STAGE_CASE(hir_stage_of()==HIR_S1_ORD, "BLOCKS 有货应判 S1b-ORD");
        int sk=hir_l2_skipped;
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(&ob,HIR_S1_ORD,&dg)==HIR_CLOSED,
                   "S1b 普通块（frame=0）必须不跑帧内偏移校验、不记 PARTIAL");
        STAGE_CASE(hir_l2_skipped==sk, "普通块不得被记成 PARTIAL");
        /* N2b：普通块**带帧**是非法组合（判据先 isfn 后 frame；反过来会把平移进 BLOCKS 的函数块打红） */
        RecBlock obad; obad.recs=&r_lw; obad.nrec=1; obad.frame=64; obad.isfn=0;
        CG.BLOCKS=&obad; CG.NBLOCKS=1;
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(&obad,HIR_S1_ORD,&dg)==HIR_REJECT,
                   "普通块带 frame!=0 必须 REJECT（isfn 与 frame 由同一动作写下，矛盾即结构损坏）");
        CG.BLOCKS=&ob; CG.NBLOCKS=1;
      }
      /* ---- N3：S2 阶段给块对象 → 必须拒 ---- */
      { long long rf[1]; long long *rfv[1]={rf}; rf[0]=rec_pack_ts(REC_KIND_LABEL,0,0,0,TY_SRC_NA);
        CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.RECF_SLABS=rfv; CG.NRECF_SLABS=1; CG.NREC=1;
        STAGE_CASE(hir_stage_of()==HIR_S2_CONCAT, "RECF 有货应判 S2-CONCAT");
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(&fb1,HIR_S2_CONCAT,&dg)==HIR_REJECT,
                   "S2 阶段给块对象必须 REJECT（块表已释放）");
        STAGE_CASE(dg.stage_bad==1, "S2 给块对象应记 stage_bad");
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(NULL,HIR_S2_CONCAT,&dg)!=HIR_UNIMPL,
                   "S2 整程序校验不许返回 UNIMPL（两层都已实现）");
      }
      CG.RECF_SLABS=NULL; CG.NRECF_SLABS=0; CG.NREC=0;
    }
    /* ---- N4：S3 —— 已释放后任何校验都必须拒，且不许读已释放内存 ---- */
    CG.HIR_FREED=1;
    STAGE_CASE(hir_stage_of()==HIR_S3_DONE, "HIR_FREED 置位后应判 S3-DONE（不能退回 S0）");
    dg.stage_bad=0;
    STAGE_CASE(hir_verify_stage(NULL,HIR_S3_DONE,&dg)==HIR_REJECT,
               "对 S3 跑校验必须 REJECT（对象已释放，说通过就是假绿）");
    STAGE_CASE(dg.stage_bad==1, "S3 校验应记 stage_bad");
    dg.stage_bad=0;
    STAGE_CASE(hir_verify_stage(NULL,HIR_S0_OPEN,&dg)==HIR_REJECT,
               "S3 状态下声明 S0 必须 REJECT（否则会把已释放态误读成未开始）");
#undef STAGE_CASE

    /* 复原（自检只在前置空态运行，仍显式还原，防将来挪位置后污染真编译） */
    CG.RECF_SLABS=s_rf; CG.NRECF_SLABS=s_ns; CG.NREC=s_n;
    CG.BLOCKS=s_bl; CG.NBLOCKS=s_nb; CG.CAPBLOCKS=s_cb;
    CG.FBLOCKS=s_fb; CG.NFBLOCKS=s_nfb; CG.HIR_FREED=s_freed;
    hir_l1_quiet=l1q; hir_l2_quiet=l2q; hir_stage_quiet=0;
    HIRV.stage_bad=stq;
    fprintf(stderr,"HIR_STAGE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* ---- 记录 -> 原文（往返校验的基准；必须逐字节匹配 emitf 输出） ---- */
static int rec_is_load(const char*n){
    return !strcmp(n,"LW")||!strcmp(n,"LH")||!strcmp(n,"LB")||!strcmp(n,"LBU")
        || !strcmp(n,"LHU")||!strcmp(n,"LW4")||!strcmp(n,"JALR");
}
static int rec_is_store(const char*n){
    return !strcmp(n,"SW")||!strcmp(n,"SH")||!strcmp(n,"SB")||!strcmp(n,"SW4");
}
static void rec_text(long long r,char*buf,int cap){
    int kind=rec_kind(r);
    if(kind==REC_KIND_EMPTY){ buf[0]=0; return; }
    if(kind==REC_KIND_LABEL){ snprintf(buf,(size_t)cap,"%s:",atom_name(rec_a(r))); return; }
    if(kind==REC_KIND_RAW||kind==REC_KIND_RAWSYM){ snprintf(buf,(size_t)cap,"%s",raw_get(rec_a(r))); return; }
    if(kind==REC_KIND_SYM){
        snprintf(buf,(size_t)cap,"ADDI %s, %s, &%s",regname(rec_b0(r)),regname(rec_b1(r)),atom_name(rec_a(r)));
        return;
    }
    if(kind>=REC_KIND_INS){
        int ix=kind-REC_KIND_INS;
        if(ix<0||!ITAB[ix].n){ buf[0]=0; return; }
        const InstDef*d=&ITAB[ix];
        int a=rec_a(r);
        if(!strcmp(d->n,"ECALL")||!strcmp(d->n,"FENCE.I")){
            /* 无操作数指令：ITAB 里是 fmt1 占位，按 fmt1 渲染会破坏往返校验
             * （自举输入 201 条 ECALL 全量降级 RAW 的根因）。 */
            snprintf(buf,(size_t)cap,"%s",d->n);
            return;
        }
        if(d->fmt==0){
            if(!strcmp(d->n,"TNOT"))
                snprintf(buf,(size_t)cap,"TNOT %s, %s",regname(rec_b0(r)),regname(rec_b1(r)));
            else
                snprintf(buf,(size_t)cap,"%s %s, %s, %s",d->n,regname(rec_b0(r)),regname(rec_b1(r)),regname(rec_c0(r)));
        } else if(d->fmt==1){
            if(rec_is_load(d->n))
                snprintf(buf,(size_t)cap,"%s %s, %d(%s)",d->n,regname(rec_b0(r)),a-REC_BIAS,regname(rec_b1(r)));
            else
                snprintf(buf,(size_t)cap,"%s %s, %s, %d",d->n,regname(rec_b0(r)),regname(rec_b1(r)),a-REC_BIAS);
        } else if(d->fmt==2){
            if(rec_is_store(d->n))
                snprintf(buf,(size_t)cap,"%s %s, %d(%s)",d->n,regname(rec_b0(r)),a-REC_BIAS,regname(rec_b1(r)));
            else
                snprintf(buf,(size_t)cap,"%s %s, %s, %s",d->n,regname(rec_b0(r)),regname(rec_b1(r)),atom_name(a));
        } else {
            if(!strcmp(d->n,"JAL"))
                snprintf(buf,(size_t)cap,"JAL %s, %s",regname(rec_b0(r)),atom_name(a));
            else
                snprintf(buf,(size_t)cap,"%s %s, %d",d->n,regname(rec_b0(r)),a-REC_BIAS);
        }
        return;
    }
    buf[0]=0;
}

/* ---- 原文 -> 记录（失败/非规范一律 RAW） ---- */
static int rec_split(const char*line,char*op,char ops[3][128],int*no){
    int nn=sscanf(line,"%31s",op);
    if(nn<1) return 0;
    const char*rest=line+strlen(op);
    while(*rest==' ') rest++;
    int k=0;
    const char*p=rest;
    while(*p&&k<3){
        while(*p==' ')p++;
        const char*q=p;
        while(*q&&*q!=',')q++;
        int L=(int)(q-p);
        if(L>127)L=127;
        memcpy(ops[k],p,(size_t)L);
        ops[k][L]=0;
        k++;
        if(*q==',')p=q+1; else break;
    }
    *no=k;
    return 1;
}
static int rec_is_num(const char*s){
    if(*s=='-'||*s=='+') s++;
    if(!*s) return 0;
    while(*s){ if(*s<'0'||*s>'9') return 0; s++; }
    return 1;
}
static int rec_parse_immbase(const char*src,int*imm,int*base){
    /* 手写扫描，不用 strchr——ty_strchr 类型串清点棘轮不因记录层新增站点回升 */
    char tmp[128];
    snprintf(tmp,sizeof(tmp),"%s",src);
    int i=0;
    while(tmp[i]&&tmp[i]!='(') i++;
    if(!tmp[i]) return 0;
    tmp[i]=0;
    char*rr=tmp+i+1;
    int j=0;
    while(rr[j]&&rr[j]!=')') j++;
    if(!rr[j]) return 0;
    rr[j]=0;
    *imm=(int)atol(tmp);
    *base=find_reg(rr);
    return *base>=0;
}
static long long rec_try(const char*line,int*ok){
    *ok=0;
    char op[32];
    char ops[3][128];
    int no=0;
    if(!rec_split(line,op,ops,&no)) return 0;
    const InstDef*d=find_inst(op);
    if(!d) return 0;
    if(d->fmt==5) return 0;                       /* TC 文本 → RAW */
    if(!strncmp(op,"CSRR",4)) return 0;           /* CSR 仅 TRVO 文本输入：走 asm_line 专用编码分支 */
    if(!strcmp(op,"ECALL")||!strcmp(op,"FENCE.I")||!strcmp(op,"FENCE")||!strcmp(op,"EBREAK")){
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,0,0);
    }
    if(d->fmt==0){
        int rd,rs1;
        if(!strcmp(op,"TNOT")){
            if(no!=2) return 0;
            rd=find_reg(ops[0]); rs1=find_reg(ops[1]);
            if(rd<0||rs1<0) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),0);
        }
        int rs2;
        if(no!=3) return 0;
        rd=find_reg(ops[0]); rs1=find_reg(ops[1]); rs2=find_reg(ops[2]);
        if(rd<0||rs1<0||rs2<0) return 0;
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),rec_cpack(rs2,0,0));
    }
    if(d->fmt==1){
        int rd=find_reg(ops[0]);
        if(rd<0) return 0;
        if(rec_is_load(op)){
            int imm=0,base=0;
            if(no!=2||!rec_parse_immbase(ops[1],&imm,&base)) return 0;
            int a=imm+REC_BIAS;
            if(a<0||a>=14348907) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rd,base),0);
        }
        if(no!=3) return 0;
        if(ops[2][0]=='&'){
            if(strcmp(op,"ADDI")) return 0;
            const char*nm=ops[2]+1;
            if(!*nm) return 0;
            int rs1=find_reg(ops[1]);
            if(rs1<0) return 0;
            int id=atom_intern(nm);
            *ok=1;
            return rec_pack(REC_KIND_SYM,id,rec_bpack(rd,rs1),0);
        }
        int rs1=find_reg(ops[1]);
        if(rs1<0) return 0;
        int imm=(int)atol(ops[2]);
        int a=imm+REC_BIAS;
        if(a<0||a>=14348907) return 0;
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rd,rs1),0);
    }
    if(d->fmt==2){
        if(rec_is_store(op)){
            int rs2=find_reg(ops[0]);
            int imm=0,base=0;
            if(rs2<0||no!=2||!rec_parse_immbase(ops[1],&imm,&base)) return 0;
            int a=imm+REC_BIAS;
            if(a<0||a>=14348907) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rs2,base),0);
        }
        int rs1=find_reg(ops[0]),rs2=find_reg(ops[1]);
        if(rs1<0||rs2<0||no!=3) return 0;
        if(rec_is_num(ops[2])) return 0;          /* 数字目标保持「先标签后 atoi」语义 → RAW */
        int id=atom_intern(ops[2]);
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,id,rec_bpack(rs1,rs2),0);
    }
    if(d->fmt==3){
        int rd=find_reg(ops[0]);
        if(rd<0||no!=2) return 0;
        if(!strcmp(op,"JAL")){
            if(rec_is_num(ops[1])) return 0;
            int id=atom_intern(ops[1]);
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,id,rec_bpack(rd,0),0);
        }
        int imm=(int)atol(ops[1]);
        int a=imm+REC_BIAS;
        if(a<0||a>=14348907) return 0;
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rd,0),0);
    }
    return 0;
}
static void rec_from_line(const char*line){
    /* M3-3c：本入口的产物一律 NA——文本路没有值类型（emitf 回退、TRVO 导入体、
     * 标签/空行），语义见 m3-pipeline.md 的 NA 发射清单。 */
    int L=(int)strlen(line);
    if(L==0){ rec_push(rec_at(rec_pack(REC_KIND_EMPTY,0,0,0),TY_SRC_NA)); return; }
    if(line[0]==' '||line[0]=='\t'){ rec_push(rec_at(rec_pack(REC_KIND_RAW,raw_add(line),0,0),TY_SRC_NA)); return; }
    if(line[L-1]==':'){
        int ok=1;
        for(int i=0;i<L-1;i++) if(line[i]==' '||line[i]=='\t'){ ok=0; break; }
        if(ok&&L-1>0&&L-1<128){
            char nm[128];
            memcpy(nm,line,(size_t)(L-1));
            nm[L-1]=0;
            rec_push(rec_at(rec_pack(REC_KIND_LABEL,atom_intern(nm),0,0),TY_SRC_NA));
            return;
        }
        rec_push(rec_at(rec_pack(REC_KIND_RAW,raw_add(line),0,0),TY_SRC_NA));
        return;
    }
    int ok=0;
    long long r=rec_try(line,&ok);
    if(ok){
        char b2[512];
        rec_text(r,b2,sizeof(b2));
        if(!strcmp(b2,line)){ rec_push(rec_at(r,TY_SRC_NA)); return; }
    }
    rec_push(rec_at(rec_pack(REC_KIND_RAW,raw_add(line),0,0),TY_SRC_NA));
}

/* M3-04 B2b-1：R/I 指令的 typed 发射。成功路径与 rec_try 的 fmt0/fmt1 分支
 * 逐字段同构，直接按字段打包 rec_push（不再 format 成文本再 sscanf/atoi）；
 * fmt/操作数/寄存器或立即数范围不符时回退到同形规整文本走 rec_from_line
 * ——回退只在异常/非规范输入发生，不进入热点。 */
static void emit_rr(const char*op,int rd,int rs1,int rs2){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==0&&strcmp(d->n,"TNOT")!=0
       &&rd>=0&&rd<32&&rs1>=0&&rs1<32&&rs2>=0&&rs2<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),rec_cpack(rs2,0,0),CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, %s",op,regname(rd),regname(rs1),regname(rs2));
    rec_from_line(buf);
}
/* B3-1（M3.5 解封 F 后端地基）：freg 专用 R 型发射原语。
 * 与 emit_rr 的差别不是「多一个名字」，而是**编号空间与失败纪律**：
 *   - emit_rr 收整数 TPOOL 编号，异常回退用 regname(x0..x31)；
 *   - emit_frr 收 freg 编号（VM 独立寄存器文件 vm/vm.c:365 的 freg[32]），
 *     opcode/字段/编号任一不合法就返回 -1 且**不产出任何记录**——绝不静默编出
 *     「按整数编号解释的 F 指令」。
 * 本原语只接 F 算术族（ITAB op=19：FADD/FSUB/FMUL/FDIV/FSQRT 及 .S 档）；
 * 比较族（op=21）、访存/转换（op=20）等能力就绪后再扩，不留半成品边界。
 * 当前调用方只有白盒自检 fcode_selftest，不碰 eval()/TPOOL/fsem。 */
static int emit_frr(const char*op,int fd,int fs1,int fs2){
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=0||d->op!=19) return -1;
    if(fd<0||fd>31||fs1<0||fs1>31||fs2<0||fs2>31) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(fd,fs1),rec_cpack(fs2,0,0),TY_SRC_NA));
    return 0;
}
/* B3-2（M3.5 解封 F 后端第二原子批）：freg 访存搬运专用原语。
 * FLW/FSW 的编号空间是**混合**的——rd/rs2 是 freg（0..31，VM 独立堆 freg[32]），
 * rs1 是整数地址寄存器（0..31，TPOOL/常驻整数堆）。两个空间同号不同物，
 * 与 emit_frr 一样绝不能借 emit_ldst 的文本回退：rec_is_load/store 名单里没有
 * F 访存，emit_ldst("FLW",fd,...) 会走 find_reg 解析 "f0" 失败 → 静默错编。
 * 字段打包与整数 LW/SW 同形（A=imm+Bias，B=rec_bpack(rd_or_fs2,rs1)），
 * 但 fd/fs 收的是 freg 编号、base 收整数编号，语义由 opcode=20 的 funct 决定。
 * 非法编号一律 return -1 且不产出记录。调用面当前只有 fmem_selftest——
 * load_mem/store_mem 的类型分派不动（float_guard 的同类型 9-tryte 载体豁免面），
 * 接进 eval 的值域切换留给 B3-3。 */
static int emit_flw(const char*op,int fd,int base,int imm){
    const InstDef*d=find_inst(op);
    long long a=(long long)imm+REC_BIAS;
    if(!d||d->fmt!=1||d->op!=20) return -1;
    if(fd<0||fd>31||base<0||base>31||a<0||a>=REC_T15) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(fd,base),0,TY_SRC_NA));
    return 0;
}
static int emit_fsw(const char*op,int fs,int base,int imm){
    const InstDef*d=find_inst(op);
    long long a=(long long)imm+REC_BIAS;
    if(!d||d->fmt!=2||d->op!=20) return -1;
    if(fs<0||fs>31||base<0||base>31||a<0||a>=REC_T15) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(fs,base),0,TY_SRC_NA));
    return 0;
}
static void emit_rr1(const char*op,int rd,int rs1){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==0&&!strcmp(d->n,"TNOT")&&rd>=0&&rd<32&&rs1>=0&&rs1<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s",op,regname(rd),regname(rs1));
    rec_from_line(buf);
}
static void emit_ri(const char*op,int rd,int rs1,long long imm){
    const InstDef*d=find_inst(op);
    long long a=imm+REC_BIAS;
    if(d&&d->fmt==1&&!rec_is_load(d->n)&&strncmp(op,"CSRR",4)!=0
       &&strcmp(d->n,"ECALL")!=0&&strcmp(d->n,"FENCE.I")!=0
       &&rd>=0&&rd<32&&rs1>=0&&rs1<32&&a>=0&&a<REC_T15){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(rd,rs1),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, %lld",op,regname(rd),regname(rs1),imm);
    rec_from_line(buf);
}
static void emit_ri_sym(const char*op,int rd,int rs1,const char*nm){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==1&&!strcmp(d->n,"ADDI")
       &&rd>=0&&rd<32&&rs1>=0&&rs1<32&&nm&&*nm){
        rec_push(rec_pack_ts(REC_KIND_SYM,atom_intern(nm),rec_bpack(rd,rs1),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, &%s",op,regname(rd),regname(rs1),nm?nm:"");
    rec_from_line(buf);
}
static void emit_ldst(const char*op,int r,int imm,int base){
    const InstDef*d=find_inst(op);
    long long a=imm+REC_BIAS;
    if(d&&r>=0&&r<32&&base>=0&&base<32&&a>=0&&a<REC_T15
       &&((d->fmt==1&&rec_is_load(d->n))||(d->fmt==2&&rec_is_store(d->n)))){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(r,base),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %d(%s)",op,regname(r),imm,regname(base));
    rec_from_line(buf);
}
static void emit_branch(const char*op,int rs1,int rs2,const char*label){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==2&&!rec_is_store(d->n)&&label&&*label&&!rec_is_num(label)
       &&rs1>=0&&rs1<32&&rs2>=0&&rs2<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,atom_intern(label),rec_bpack(rs1,rs2),0,TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, %s",op,regname(rs1),regname(rs2),label?label:"");
    rec_from_line(buf);
}
static void emit_jal(int rd,const char*label){
    const InstDef*d=find_inst("JAL");
    if(d&&d->fmt==3&&label&&*label&&!rec_is_num(label)&&rd>=0&&rd<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,atom_intern(label),rec_bpack(rd,0),0,TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"JAL %s, %s",regname(rd),label?label:"");
    rec_from_line(buf);
}
static void emit_label(const char*name){
    int ok=name&&*name?1:0;
    if(ok){
        int L=(int)strlen(name);
        if(L>=128) ok=0;
        for(int i=0;i<L;i++) if(name[i]==' '||name[i]=='\t'){ ok=0; break; }
    }
    if(ok){ rec_push(rec_pack_ts(REC_KIND_LABEL,atom_intern(name),0,0,TY_SRC_NA)); return; }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s:",name?name:"");
    rec_from_line(buf);
}
static void emit_lui(int rd,long long imm){
    const InstDef*d=find_inst("LUI");
    long long a=imm+REC_BIAS;
    if(d&&d->fmt==3&&rd>=0&&rd<32&&a>=0&&a<REC_T15){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(rd,0),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"LUI %s, %lld",regname(rd),imm);
    rec_from_line(buf);
}
/* W2.4-③c：原 emitf("JALR ...") / emitf("LIT%d ...") 调用点转录为 typed record。
 * 与文本路 rec_try 逐字段同构，显式 TY_SRC_NA（文本路无值类型），产物逐字节不变。 */
static void emit_jalr0(int rd,int rs1){
    const InstDef*d=find_inst("JALR");
    if(d&&d->fmt==1&&rd>=0&&rd<32&&rs1>=0&&rs1<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)REC_BIAS,
                             rec_bpack(rd,rs1),0,TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"JALR %s, 0(%s)",regname(rd),regname(rs1));
    rec_from_line(buf);
}
static void emit_tlit(int k,int rd,int rs1){
    char op[8];
    const InstDef*d;
    snprintf(op,sizeof(op),"LIT%d",k);
    d=find_inst(op);
    if(d&&d->fmt==0&&rd>=0&&rd<32&&rs1>=0&&rs1<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                             rec_bpack(rd,rs1),rec_cpack(0,0,0),TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, zero",op,regname(rd),regname(rs1));
    rec_from_line(buf);
}
static void emit0(const char*op){
    const InstDef*d=find_inst(op);
    if(d&&(!strcmp(d->n,"ECALL")||!strcmp(d->n,"FENCE.I")||!strcmp(d->n,"FENCE")||!strcmp(d->n,"EBREAK"))){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,0,0,TY_SRC_NA)); return;
    }
    rec_from_line(op);
}
/* TVO 导入体等直接文本行的入口（与 emitf 同一条记录化路径） */
static void out_emit_line(const char*line){ rec_from_line(line); }
/* 记录整体归还：汇编映像（assemble_all）生成之后记录/atom/RAW 再无读者。
   一次性释放，给 write_trv2 的 off/stream 留连续空洞（M3-02 §6.4）。 */
static void cg_out_release(void){
    CG.HIR_FREED=1;   /* A15：阶段 S3。释放后 NREC/BLOCKS/RECF 全 0，与 S0 同形，只能靠这个标记区分 */
    for(int b=0;b<CG.NFBLOCKS;b++) free(CG.FBLOCKS[b].recs);
    free(CG.FBLOCKS); CG.FBLOCKS=NULL; CG.NFBLOCKS=0;
    for(int b=0;b<CG.NBLOCKS;b++) free(CG.BLOCKS[b].recs);
    free(CG.BLOCKS);
    CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.CAPBLOCKS=0;
    if(CG.RECF_SLABS) rec_view_free();
    for(int s=0;s<CG.NREC_SLABS;s++) free(CG.REC_SLABS[s]);
    free(CG.REC_SLABS);
    CG.REC_SLABS=NULL; CG.NREC_SLABS=0; CG.CAPREC_SLABS=0;
    for(int i=0;i<CG.NRAW;i++) free(CG.RAW_TXT[i]);
    free(CG.RAW_TXT);
    CG.RAW_TXT=NULL; CG.NRAW=0; CG.CAPRAW=0;
    CG.NREC=0;
    for(int i=0;i<CG.NATOM;i++) free(CG.ATOM_NAME[i]);
    free(CG.ATOM_NAME); free(CG.ATOM_H);
    CG.ATOM_NAME=NULL; CG.NATOM=0; CG.CAPATOM=0;
    CG.ATOM_H=NULL; CG.ATOM_CAP=0;
}
static char* newlbl(const char*tag){
    char b[32]; snprintf(b,sizeof(b),"_L%d",++CG.LBL);
    if(CG.CUR_LOWER_FN>=0){
        int id=atom_intern(b);
        if(CG.NLBL_SEQ>=CG.CAPLBL_SEQ){
            int nc=CG.CAPLBL_SEQ?CG.CAPLBL_SEQ*2:256;
            CG.LBL_SEQ_FN=realloc(CG.LBL_SEQ_FN,(size_t)nc*sizeof(int));
            CG.LBL_SEQ_ATOM=realloc(CG.LBL_SEQ_ATOM,(size_t)nc*sizeof(int));
            if(!CG.LBL_SEQ_FN||!CG.LBL_SEQ_ATOM){ fprintf(stderr,"trirv_cc: out of memory（标签序）\n"); exit(125); }
            CG.CAPLBL_SEQ=nc;
        }
        CG.LBL_SEQ_FN[CG.NLBL_SEQ]=CG.CUR_LOWER_FN;
        CG.LBL_SEQ_ATOM[CG.NLBL_SEQ]=id;
        CG.NLBL_SEQ++;
    }
    (void)tag; return strdup(b);
}
static void lbl(const char*s){ emit_label(s); }

/* 相邻跳转消除（记录级）：`JAL zero, L` 紧邻 `L:` 时等于空转，直接删掉。
 * 只处理"跳转目标就是下一条指令"这一种，语义上恒等，不依赖数据流分析。 */
static int drop_jump_span(long long *a,int n){
    int w=0;
    for(int i=0;i<n;i++){
        long long r=a[i];
        int skip=0;
        int kind=rec_kind(r);
        if(kind>=REC_KIND_INS){
            int ix=kind-REC_KIND_INS;
            if(ITAB[ix].n&&ITAB[ix].fmt==3&&!strcmp(ITAB[ix].n,"JAL")&&rec_b0(r)==0){
                int id=rec_a(r);
                for(int j=i+1;j<n;j++){
                    long long q=a[j];
                    if(rec_kind(q)==REC_KIND_LABEL){ if(rec_a(q)==id) skip=1; }
                    else break;                       /* 标签之后还有指令，就不是空转 */
                }
            }
        }
        if(!skip) a[w++]=r;
    }
    return w;
}
static void drop_jump_to_next(void){
    for(int b=0;b<CG.NBLOCKS;b++) CG.BLOCKS[b].nrec=drop_jump_span(CG.BLOCKS[b].recs,CG.BLOCKS[b].nrec);
    if(CG.NREC){
        long long *t=malloc(sizeof(long long)*(size_t)CG.NREC);
        if(!t){ fprintf(stderr,"trirv_cc: out of memory（drop 视图）\n"); exit(125); }
        for(int i=0;i<CG.NREC;i++) t[i]=rec_getv(i);
        int w=drop_jump_span(t,CG.NREC);
        for(int i=0;i<w;i++) rec_setv(i,t[i]);
        CG.NREC=w;
        free(t);
    }
    hir_verify_stage(NULL,HIR_S1_ORD,&HIRV_DG_DROP);    /* A14 接线 / A15 阶段：append_fblocks 后属 S1b */
}


static int reg_free(int r){ return !CG.USEDREG[r]; }
static void reg_take(int r){ if(r>0&&r<32) CG.USEDREG[r]=1; }
static void pp_set(int leaf,int nparams){
    static int cpup[6]={22,23,24,25,26,9};
    if(leaf&&nparams<8){
        int k=0;
        for(int i=nparams;i<8;i++) CG.PP_POOL[k++]=10+i;   /* a_nparams .. a7 */
        CG.reg_pool_n=k; CG.PP_SAVED=0;
    } else {
        for(int i=0;i<6;i++) CG.PP_POOL[i]=cpup[i];
        CG.reg_pool_n=6; CG.PP_SAVED=1;
    }
}
static int reg_alloc_persistent(void){
    for(int i=0;i<CG.reg_pool_n;i++)
        if(CG.PP_POOL[i]>=0&&reg_free(CG.PP_POOL[i])){ reg_take(CG.PP_POOL[i]); return CG.PP_POOL[i]; }
    return -1;   /* 溢出到栈 */
}

static int scope_new(int parent){
    GROW(CG.SCOPE_PARENT,CG.CAPSCOPE,CG.NSCOPE,int);
    CG.SCOPE_PARENT[CG.NSCOPE]=parent;
    return CG.NSCOPE++;
}
/* s 是否在当前节点 cur 的祖先链上（含自身）。根 0 的 parent=-1。 */
static int scope_visible(int s,int cur){
    while(cur>=0){ if(cur==s) return 1; if(cur==0) break; cur=CG.SCOPE_PARENT[cur]; }
    return 0;
}
/* 当前作用域可见的最后一个（最内层）同名局部 */
/* 名字解析（2026-12-04 根修）：沿当前作用域父链可见的 LocVar 里取**最内层**
 * 作用域的那个，同层才比声明先后。旧实现只按"后声明者优先"——外层块里晚于
 * 内层块声明的同名变量会抢走内层块的全部引用：`{ struct S *a=&l; a->sym; }
 * long a;` 报 unknown member；换成指针/元素类型不同的版本则静默按外层类型
 * 缩放下标、取成员（合法 C， tri-tcc 正确）。自编译源码不踩此形态。 */
static int scope_depth(int s){
    int d=0;
    while(s>0&&CG.SCOPE_PARENT[s]>=0&&d<1024){ s=CG.SCOPE_PARENT[s]; d++; }
    return d;
}
static LocVar* findloc_at(const char*name,int scope){
    LocVar*best=NULL; int bd=-1;
    for(int i=0;i<CG.NLOC;i++){
        if(strcmp(CG.LOC[i].name,name)||!scope_visible(CG.LOC[i].scope,scope)) continue;
        int d=scope_depth(CG.LOC[i].scope);
        if(d>=bd){ bd=d; best=&CG.LOC[i]; }         /* 同深度：后声明者优先 */
    }
    return best;
}
static LocVar* findloc_any(const char*name);
/* 严格 C 作用域：只按当前节点祖先链可见性解析；块外引用必须由前端
 * 生成合法 C（0.1.20 根修：cpp lowering 已提升 RAII 存储/包裹 try 块）。 */
static LocVar* findloc(const char*name){
    return findloc_at(name,CG.CUR_SCOPE);
}
static int loc_or_glob_exists(const char *name){
    if(findloc(name)) return 1;
    return global_find(name)!=NULL;
}
/* 同一作用域内已有同名（C 非法重声明）；跨层同名是合法遮蔽 */
static LocVar* findloc_exact(const char*name,int scope){
    for(int i=CG.NLOC-1;i>=0;i--)
        if(!strcmp(CG.LOC[i].name,name)&&CG.LOC[i].scope==scope) return &CG.LOC[i];
    return NULL;
}
/* 链接期未定义检测用：本函数任意作用域的局部都算已知 */
static LocVar* findloc_any(const char*name){
    for(int i=CG.NLOC-1;i>=0;i--) if(!strcmp(CG.LOC[i].name,name)) return &CG.LOC[i];
    return NULL;
}
/* 取一个可写的局部变量槽（必要时扩容） */
static LocVar* loc_new(void){
    GROW(CG.LOC,CG.CAPLOC,CG.NLOC,LocVar);
    LocVar*v=&CG.LOC[CG.NLOC++];
    memset(v,0,sizeof(*v));
    return v;
}

/* tp(x4)：立即数/常量装配专用 scratch，不参与表达式池，也不碰 t6（变参参数块基址） */
static const int SCRATCH=4;

/* 装一个 |n| <= (3^20-1)/2 的有符号段：LUI(13 trit) + ADDI(7 trit，带借位) */
static void load_seg(int reg, long long n){
    if(n<0){ load_seg(reg,-n); emit_rr("SUB", reg, ZERO, reg); return; }
    long long h=n/2187, lo=n%2187;         /* 2187=3^7 */
    const long long HALF7=(2187-1)/2;
    if(lo>HALF7){ lo-=2187; h++; }
    if(h==0) emit_ri("ADDI", reg, ZERO, lo);
    else { emit_lui(reg, h); if(lo) emit_ri("ADDI", reg, reg, lo); }
}
/* load_imm：把 45-trit 立即数装入 reg，按 3^20 平衡分段（对齐 cc.py） */
static void load_imm128(int reg, tri_wide n);
static void load_imm(int reg, long long n){ load_imm128(reg,(tri_wide)n); }
static void load_imm128(int reg, tri_wide n){
    if(n==0){ emit_ri("ADDI", reg, ZERO, 0); return; }
    const tri_wide B=3486784401LL;         /* 3^20 */
    const tri_wide HALFB=(B-1)/2;
    long long segs[8], ns=0; tri_wide m=n;
    while(m){ tri_wide seg=m%B; m/=B;
        if(seg>HALFB){ seg-=B; m++; } segs[ns++]=(long long)seg; }
    if(ns==0){ emit_ri("ADDI", reg, ZERO, 0); return; }
    if(ns>1 && reg==SCRATCH){
        /* 坑实录：多段装载经 load_seg(SCRATCH,...) 中转，reg==SCRATCH 时
           每段覆写前段（3^20 装完即被 0 段清零 → REMU 除零 → 窄化恒 0）。
           调用方改用 tacq 临时寄存器。 */
        fprintf(stderr,"load_imm: multi-segment into SCRATCH(tp) unsupported\n");
        exit(1);
    }
    load_seg(reg, segs[ns-1]);
    for(int i=ns-2;i>=0;i--){
        emit_ri("SLLI", reg, reg, 20);
        load_seg(SCRATCH, segs[i]);
        emit_rr("ADD", reg, reg, SCRATCH);
    }
}

/* ============ 三值本征位运算/移位（2026-11-22 方言拍板，方案 A 退役） ============
 * C 方言的 & | ^ ~ << >> 就是 ISA 本征指令，逐 trit 直发，各 1 条、零工作寄存器：
 *   & = TAND(min)   | = TOR(max)   ^ = XOR((ta+tb) mod 3)   ~ = TNOT(2-t，~0 = -1)
 *   << = SLL/SLLI ×3^k；>> 无符号 = SRL raw ÷3^k、有符号 = SRA ÷3^k 向零截断
 *   （≡ 除法口径：a>>k ≡ a/3^k；k≥45 商恒 0——×3^45 ≡ 0 且 |x|<3^45=除数）
 * 勿混口径：a^-1 是逐 trit 数字递减 (t+2)%3，≠ TNOT（2-t）；
 * 本征 XOR 不自反：a^a = 逐 trit 2a mod 3 ≠ 0（三进制固有，勿按二进制直觉用）。
 * 历史（方案 A，2026-11-19~11-22）：C 二进制语义靠 72 位位游标软件模拟，
 * 每次位运算 ~750 条动态指令 + 按函数抢占 5-7 个 callee-saved 工作寄存器
 * （不够硬报错）——语义层退役后这些成本整体消失。 */
static void emit_shl_k(int dst,int aR,long long k){
    if(k<=0){ if(dst!=aR) emit_ri("ADDI", dst, aR, 0); return; }
    if(k>=45){ emit_ri("ADDI", dst, ZERO, 0); return; }   /* ×3^k ≡ 0 mod 3^45 */
    if(dst!=aR) emit_ri("ADDI", dst, aR, 0);
    emit_ri("SLLI", dst, aR, k);
}

static void emit_shr_k(int dst,int aR,long long k,int uns){
    if(k<=0){ if(dst!=aR) emit_ri("ADDI", dst, aR, 0); return; }
    if(k>=45){
        /* |x| < 3^45 = 除数 → 向零截断商恒 0（无符号/有符号同） */
        emit_ri("ADDI", dst, ZERO, 0);
        return;
    }
    if(dst!=aR) emit_ri("ADDI", dst, aR, 0);
    emit_ri(uns?"SRLI":"SRAI", dst, aR, k);
}


/* ADR-45 后第一条进编译器源码的 _Static_assert：两张平行表必须等长。只写宿主与 guest 恒成立的关系，
 * 不写死平台字节数（实现标准锁的规则 F 会拦后者）。trirv_cc 的常量求值不认带 sizeof 的条件表达式
 * （`ARENA_ALIGN % sizeof(void *) == 0` 被拒，2026-12-05 实测）——断言写法以三列都编得过为准。 */
_Static_assert(sizeof CG.CC_V / sizeof CG.CC_V[0] == sizeof CG.CC_R / sizeof CG.CC_R[0], "45-trit 常量值表与残数表等长");
static int float_slot_node_need(Node*n);
/* 常量收集与显式槽需求共用一遍 AST（W2.4-③a：替代独立 farith_slot_walk）。
 * collect_consts=0 仅用于 VLA 维度表达式（旧实现不收集其中的常量，但槽需求要扫到）。
 * 返回 1 = 本子树需要 F raw 搬运槽。 */
static int collect_fn_consts(Node*n,int collect_consts){
    int saved, need=0;
    if(!n) return 0;
    saved=CG.CUR_SCOPE;
    if((n->k==N_BLOCK||n->k==N_SWITCH||n->k==N_FOR)&&n->scope) CG.CUR_SCOPE=n->scope;
    need=float_slot_node_need(n);
    if(n->k==N_NUM){
        if(collect_consts&&CG.CC_N<CC_MAX){
            tri_wide v=n->numw;                    /* 必须用全精度：3^40 已超 long long */
            tri_wide av=v<0?-v:v;
            if(av>1093){
                int dup=0;
                for(int i=0;i<CG.CC_N;i++) if(CG.CC_V[i]==v){ dup=1; break; }
                if(!dup) CG.CC_V[CG.CC_N++]=v;
            }
        }
        CG.CUR_SCOPE=saved;
        return need;
    }
    {
        Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
        for(int i=0;i<10;i++) if(collect_fn_consts(all[i],collect_consts)) need=1;
    }
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(collect_fn_consts(n->lx->items[i],collect_consts)) need=1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(collect_fn_consts(n->cx->args[i],collect_consts)) need=1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(collect_fn_consts(n->dx->dinit[i],collect_consts)) need=1;
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(collect_fn_consts(n->dx->dvla_dims[i][d],0)) need=1;
    CG.CUR_SCOPE=saved;
    return need;
}

static int has_call(Node*n);   /* forward */
static int has_any_call(Node*n);   /* forward */

static void too_deep(int off){
    (void)off;
    fprintf(stderr,"UNSUPPORTED: expression nesting needs more than %d temps\n",CG.TN);
    exit(2);
}
/* 7-trit 访存偏移范围检查：超出就明确拒绝，不能悄悄错位 */
static void chk_off(int off){
    if(off>1093||off<-1093){
        fprintf(stderr,"UNSUPPORTED: frame offset %d exceeds 7-trit range\n",off);
        exit(2);
    }
}
static int tacq(void){ if(CG.TDN>=CG.TN) too_deep(0); return CG.TPOOL[CG.TDN++]; }

/* 表达式求值的"可写性"约定
 * -------------------------
 * 为了让 `s = s + i` 直接落在变量自己的寄存器上（而不是先算进 t、再拷回 s），
 * eval 允许把常驻寄存器（s 系列）当作只读结果返给上级。能否覆写由 in_tpool 判定：
 *   - 在 TPOOL 里   -> 本次表达式的私有临时，可以当目标寄存器随手写
 *   - 不在 TPOOL 里 -> 变量/参数的常驻寄存器，只能读
 * 任何"要往结果里写"的地方都必须先过 dstof()，否则会写坏变量。
 * 两个集合不相交（TPOOL={5,6,7,28,29,30}，s 系={9,18..27}），判定是精确的。 */
/* U2 硬约束：freg 虚拟号 64..95（TRV_FVAL_BASE 起）不是整数 TPOOL 号，
 * 即使数值偶然与某个物理号同形也必须判否——否则 dstof/rwcopy 会把 freg 号
 * 当可写整数临时，emit_rr 再按整数寄存器解释，静默错编。整数路径逐字节不变：
 * 只在循环前加一道值域排除，TPOOL 内容/顺序/分配器一律不动。 */
static int in_tpool(int r){
    if(r>=TRV_FVAL_BASE && r<TRV_FVAL_BASE+32) return 0;
    for(int i=0;i<CG.TN;i++) if(CG.TPOOL[i]==r) return 1;
    return 0;
}
/* 为 src 的结果挑一个可写目标：src 本身可写就复用，否则另取临时。
   注意它只分配目标、不搬值——适合 "dst = op(src)" 这种 dst 由指令写入的场合。 */
static int dstof(int src){ return in_tpool(src)? src : tacq(); }
/* 把 src 复制到一个可写寄存器（src 是常驻寄存器、后面要就地累加/加偏移时用） */
static int rwcopy(int src){
    if(in_tpool(src)) return src;
    int t=tacq();
    emit_ri("ADDI", t, src, 0);
    return t;
}

/* 整块拷贝：dst/src 都是地址寄存器，struct 尺寸已按 9 tryte 对齐（见 struct_def）。
 * 用一个固定 scratch 走字，不占临时池 —— 与 N_ASSIGN 的结构体赋值同一套做法。 */
static Type *call_fn_type(Node *n);               /* 调用点的被调函数类型（定义在 expr_type_adt 之前） */
static Type *call_ret_adt(Node *n);
static void copy_words(int dstReg,int srcReg,int bytes){
    for(int o=0;o<bytes;o+=9){
        emit_ldst("LW", SCRATCH, o, srcReg);
        emit_ldst("SW", SCRATCH, o, dstReg);
    }
}

/* 0.1.18：调用实参暂存块编号。嵌套调用（f(g(x))）若共用同一个 ARG_OFF 区，
 * 内层 g 的实参写回会把外层已暂存的 x 覆盖（自举运行面根因：chain(f,mk())）。
 * 每个调用按嵌套深度用独立块；深度在 AST 上确定，帧大小先于代码生成。 */
static void call_argblk_walk(Node*n,int depth,int *maxd){
    if(!n) return;
    if(n->k==N_CALL){
        n->cx->argblk=depth;
        if(depth>*maxd) *maxd=depth;
        depth++;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) call_argblk_walk(all[i],depth,maxd);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) call_argblk_walk(n->lx->items[i],depth,maxd);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) call_argblk_walk(n->cx->args[i],depth,maxd);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) call_argblk_walk(n->dx->dinit[i],depth,maxd);
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) call_argblk_walk(n->dx->dvla_dims[i][d],depth,maxd);
    /* 复合语句体/分支等已由 all[] 覆盖；switch 的 items 单独走 */
}
/* sret 调用点缓冲编号：每个"返回 struct 的调用"各占一块独立缓冲，避免
 * f(g(),h()) 里两个缓冲互相覆盖。帧大小必须先于代码生成确定，所以先走一遍 AST
 * 编号；字段固定在节点上（每个节点只生成一次代码），循环里复用同一块是安全的。 */
/* ===================== 聚合体语境 × 无签名函数指针·护栏（M2-3a B2）=====================
 * 函数指针现在带签名：局部变量 / 形参 / 成员 / 全局 / 别名上的函数指针，调用点按被调的函数类型建立
 * 返回缓冲区（sret_slot_walk、eval_r 的 N_CALL），经函数指针按值返回聚合体与直接调用同一套。
 * 仍会有被调对象的类型里没有签名的时候——函数指针被强转成别的指针类型再调用（C 里本就是未定义
 * 行为）、原型没写全的返回值等。这时返回类型未知、缓冲区无从建立：值语境要聚合体就必须报错，
 * 不能回到「把 a0 当标量取回」的静默错编（ADR-48 的原始症状）。
 * 时机：代码生成期，sret_slot_walk 定完本函数每个调用的函数类型之后。类型信息比解析期全（局部变量
 * 的 Type* 已建），判定按「这个调用有没有签名」而不是「是不是经函数指针」。ADR-48 的解析期止血
 * （fnptr_agg_walk 一族）因此整体撤除；它查不到的三处（被调没见过原型时的做实参、省略花括号的聚合体
 * 成员之后带尾项、结果被丢弃）对带签名的调用是正确的代码，对无签名的调用前两处在此报错。 */
static int loc_or_glob_exists(const char *name);  /* 代码生成期：名字是不是本函数的局部 / 形参，或全局对象 */
static int call_untyped_fnptr(Node *n){
    if(!n||n->k!=N_CALL) return 0;
    if(!n->cx->fty) n->cx->fty=call_fn_type(n);        /* 合并遍先做验证时也要先建签名缓存 */
    if(n->cx->fty) return 0;                            /* 签名已知：调用点已按它处理 */
    if(n->s[0]=='(') return 1;                          /* (*fp)(…) / o.f(…) / tab[i](…) / pick(0)(…) */
    return loc_or_glob_exists(n->s);                    /* 裸名字：函数指针变量被调 */
}
/* 源表达式的值是不是「无签名的函数指针调用」（三目的的某一臂是也算）；是则带出调用所在行 */
static int agg_src_is_untyped_call(Node *e, int *line){
    if(!e) return 0;
    if(e->k==N_CALL){ if(call_untyped_fnptr(e)){ if(line) *line=(int)e->numw; return 1; } return 0; }
    if(e->k==N_IF) return agg_src_is_untyped_call(e->then,line)||agg_src_is_untyped_call(e->els,line);
    return 0;
}
static void untyped_agg_error(int line){
    cx_errorf("L%d: error: call through an object with no function type where a struct/union value is required"
              "——被调对象的类型不带函数签名（强转过的指针、原型没写全的返回值等），建立不了返回缓冲区；"
              "请用带完整签名的函数指针类型\n",line);
}
static int expr_is_agg_value(Node *e){
    Type *t=e?expr_type_adt(e):NULL;
    TypeKind k=t?type_kind(t):TY_VOID;
    return k==TY_STRUCT||k==TY_UNION||k==TY_ARRAY;
}
/* 初始化式里值语境要聚合体的位置：单个表达式对聚合体目标；初始化表 → 数组的每个元素、结构体
 * 的逐成员对位（成员自己带花括号就递归进去）。花括号省略时，聚合体成员位置上的表达式按 C 语义
 * 既可能整体初始化该成员、也可能只填它第一个标量成员——无签名的调用分不出来，一律报错。
 * M3-3b B3-a：adt = 当前位置目标的语义类型（原类型串形参退役；数组 / 聚合体判定按 Type*，
 * 匿名槽取 slot_adt——注入成员的 m[i].adt 是它自己的类型，不是匿名聚合体的）。 */
static void untyped_agg_init(Node *init, Type *adt, int line){
    StructDef *sd; int i, n, cl;
    if(!init) return;
    if(init->k!=N_INITLIST){
        cl=line;
        if(struct_of(adt)&&agg_src_is_untyped_call(init,&cl)) untyped_agg_error(cl);
        return;
    }
    n=init->lx->nitems;
    if(adt&&type_kind(adt)==TY_ARRAY){
        for(i=0;i<n;i++) untyped_agg_init(init->lx->items[i],type_base(adt),line);
        return;
    }
    sd=struct_of(adt);
    if(!sd) return;                           /* 标量的 {x}：里面没有聚合体目标 */
    for(i=0;i<sd->nm&&i<n;i++){
        Node *it=init->lx->items[i];
        Type *mat=slot_adt(sd,i);
        if(it->k==N_INITLIST){ untyped_agg_init(it,mat,line); continue; }
        if(struct_of(mat)||(mat&&type_kind(mat)==TY_ARRAY)){   /* C2-b */
            cl=line;
            if(agg_src_is_untyped_call(it,&cl)) untyped_agg_error(cl);
            if(!expr_is_agg_value(it)) return;
        }
    }
}
/* fnret = 当前函数返回类型的语义类型（return 语句的语境）。line = 声明 / 语句所在行，调用自己带行时用调用行。 */
static void untyped_agg_walk(Node *n, Type *fnret, int line, int *sret_cur, int validate){
    Type *lt; TypeKind lk; int i, cl, saved;
    if(!n) return;
    if(n->k==N_INITLIST){
        /* 旧实现只在聚合体目标语境走 untyped_agg_init；sret 编号仍需进入 items，但不重复验证。 */
        if(n->lx) for(i=0;i<n->lx->nitems;i++) untyped_agg_walk(n->lx->items[i],fnret,line,sret_cur,0);
        return;
    }
    saved=CG.CUR_SCOPE;                     /* 与 gen_stmt 同步切换作用域 */
    if((n->k==N_BLOCK||n->k==N_SWITCH||n->k==N_FOR)&&n->scope) CG.CUR_SCOPE=n->scope;
    if(n->k==N_CALL){
        n->cx->sret_off=-1;
        /* M2-3a B2：经函数指针的调用按被调的函数类型建立返回缓冲区（此前只有按名字的直接调用认得出）。
           这一趟在 collect_decls 之后，局部变量 / 形参 / 全局的语义类型都已就位；定下即缓存在节点上。 */
        n->cx->fty=call_fn_type(n);
        { Type*rtt=call_ret_adt(n);                      /* M3-3b B2：直接调用也取语义返回类型，串层兜底退役 */
          if(struct_of(rtt)){ n->cx->sret_off=*sret_cur;
            *sret_cur += (int)type_size(rtt); } }
        if(validate&&!call_untyped_fnptr(n))
            for(i=0;i<n->cx->nargs;i++){
                cl=(int)n->numw;
                if(agg_src_is_untyped_call(n->cx->args[i],&cl)&&struct_of(fn_param_adt_now(n->s,i))) untyped_agg_error(cl);
            }
    }
    if(n->k==N_COMPOUND){
        /* 复合字面量的匿名临时缓冲（帧内，与 sret 缓冲同区）；偏移借调用负载存放 */
        if(!n->cx) n->cx=ext_alloc(sizeof(NodeCallExt));
        n->cx->sret_off=*sret_cur; *sret_cur+=(int)type_size(n->cx->fty);   /* C2-c：目标语义类型随节点 */
    }
    if(validate) switch(n->k){
    case N_DECL:
        for(i=0;i<n->dx->ndecls;i++) untyped_agg_init(n->dx->dinit[i],n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL,line);
        break;
    case N_RETURN:
        cl=line;
        if(struct_of(fnret)&&agg_src_is_untyped_call(n->expr,&cl)) untyped_agg_error(cl);
        break;
    case N_ASSIGN:
        lt=expr_type_adt(n->l); lk=lt?type_kind(lt):TY_VOID;
        cl=line;
        if((lk==TY_STRUCT||lk==TY_UNION)&&agg_src_is_untyped_call(n->r,&cl)) untyped_agg_error(cl);
        break;
    case N_MEMBER: case N_INDEX:
        cl=line;
        if(agg_src_is_untyped_call(n->l,&cl)) untyped_agg_error(cl);
        break;
    default: break;
    }
    /* 全部子节点：块语句、分支、循环体、实参、初始化式都走到底 */
    untyped_agg_walk(n->l,fnret,line,sret_cur,validate); untyped_agg_walk(n->r,fnret,line,sret_cur,validate); untyped_agg_walk(n->e,fnret,line,sret_cur,validate);
    untyped_agg_walk(n->cond,fnret,line,sret_cur,validate); untyped_agg_walk(n->then,fnret,line,sret_cur,validate); untyped_agg_walk(n->els,fnret,line,sret_cur,validate);
    untyped_agg_walk(n->init,fnret,line,sret_cur,validate); untyped_agg_walk(n->step,fnret,line,sret_cur,validate);
    untyped_agg_walk(n->expr,fnret,line,sret_cur,validate); untyped_agg_walk(n->stmt,fnret,line,sret_cur,validate);
    if(n->lx) for(i=0;i<n->lx->nitems;i++) untyped_agg_walk(n->lx->items[i],fnret,line,sret_cur,validate);
    if(n->cx) for(i=0;i<n->cx->nargs;i++) untyped_agg_walk(n->cx->args[i],fnret,line,sret_cur,validate);
    if(n->dx&&n->dx->dinit) for(i=0;i<n->dx->ndecls;i++) untyped_agg_walk(n->dx->dinit[i],fnret,line,sret_cur,validate);
    if(n->dx&&n->dx->dvla_dims) for(i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) untyped_agg_walk(n->dx->dvla_dims[i][d],fnret,line,sret_cur,validate);
    CG.CUR_SCOPE=saved;
}

static const char* binop_insn(const char*op){
    /* & | ^ << >> 已由 N_BIN 本征直发接管（TAND/TOR/XOR/SLL 系，2026-11-22
     * 方言拍板）——落到这里即路由 bug。历史上这里曾硬报错「二进制位运算需要
     * 软件模拟」（方案 A 时代口径）；更早还有 `<<` 直译 SLL 致 x<<1=×3 的坑，
     * 本征化后 ×3^k 恰是定义，不再是坑。 */
    if(!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")||
       !strcmp(op,"<<")||!strcmp(op,">>")){
        fprintf(stderr,"internal: 位运算/移位 %s 应由 N_BIN 本征直发生成，不该走到 binop_insn\n",op);
        exit(2);
    }
    static const char*m[]={
        "+","ADD","-","SUB","*","MUL","/","DIV","%","REM",NULL};
    for(int i=0;m[i];i+=2) if(!strcmp(op,m[i])) return m[i+1];
    return NULL;
}
/* 关系运算：dst = (a op b) 0/1 */
static void emit_rel_u(const char*op,int dst,int a,int b,int uns);
static void emit_rel_u(const char*op,int dst,int a,int b,int uns){
    const char*SL = uns?"SLTU":"SLT";
    if(!strcmp(op,"<"))       emit_rr(SL, dst, a, b);
    else if(!strcmp(op,">=")){ emit_rr(SL, dst, a, b); emit_ri("SLTIU", dst, dst, 1); }
    else if(!strcmp(op,">"))  emit_rr(SL, dst, b, a);
    else if(!strcmp(op,"<=")){ emit_rr(SL, dst, b, a); emit_ri("SLTIU", dst, dst, 1); }
    else if(!strcmp(op,"==")){ emit_rr("SUB", dst, a, b); emit_ri("SLTIU", dst, dst, 1); }
    else if(!strcmp(op,"!=")){ emit_rr("SUB", dst, a, b); emit_rr("SLTU", dst, ZERO, dst); }
    else too_deep(1);
}

/* 具名 syscall -> 编号 */
static int syscall_no(const char*name){
    static const char*sys[]={"write","read","read8","write8","exit","brk","getcwd","openat","close",
        "lseek","readv","writev","newfstatat","fstat","exit_group","set_tid_address",
        "futex","clock_gettime","sched_yield","rt_sigaction","rt_sigprocmask",
        "rt_sigreturn","uname","getpid","gettid","munmap","mmap","mprotect","getrandom",
        "coreid","msend","mrecv","mrecvw","mipi","unlink","rename",NULL};
    static const int num[]={64,63,5000,5001,93,214,17,56,57,62,65,66,79,80,94,96,98,113,124,
        134,135,139,160,172,178,215,222,226,278,
        5010,5011,5012,5013,5014,
        87,82};   /* 6.3b：虚拟磁盘 unlink/rename */
    for(int i=0;sys[i];i++) if(!strcmp(name,sys[i])) return num[i];
    return -1;
}

/* 函数标签 -> 指令地址（tryte）；不在函数表返回 -1。
 * 标签行在 OUT 里不占指令槽，普通指令按顺序计数。 */
static int fn_label_addr(const char*name){
    int in_fns=0;
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),name)){ in_fns=1; break; }
    if(!in_fns) return -1;
    int id=atom_lookup(name);
    if(id<0) return -1;
    int idx=0;                              /* codegen 期口径：标签前的非标签记录数 */
    for(int b=0;b<CG.NFBLOCKS;b++){
        for(int k=0;k<CG.FBLOCKS[b].nrec;k++){
            long long r=CG.FBLOCKS[b].recs[k];
            if(rec_kind(r)==REC_KIND_LABEL){
                if(rec_a(r)==id) return idx*4;
                continue;
            }
            if(rec_kind(r)==REC_KIND_EMPTY) continue;
            idx++;
        }
    }
    for(int b=0;b<CG.NBLOCKS;b++){
        for(int k=0;k<CG.BLOCKS[b].nrec;k++){
            long long r=CG.BLOCKS[b].recs[k];
            if(rec_kind(r)==REC_KIND_LABEL){
                if(rec_a(r)==id) return idx*4;
                continue;
            }
            if(rec_kind(r)==REC_KIND_EMPTY) continue;
            idx++;
        }
    }
    for(int k=0;k<CG.NREC;k++){
        long long r=rec_getv(k);
        if(rec_kind(r)==REC_KIND_LABEL){
            if(rec_a(r)==id) return idx*4;
            continue;
        }
        if(rec_kind(r)==REC_KIND_EMPTY) continue;
        idx++;
    }
    return -1;
}
/* 名字是否已知为函数：本单元有体（fn_label_addr 可数）或导入体（FNS 条目
 * fbody==NULL，标签在 TVO_OUT 拼入 OUT 末尾）。导入函数的地址引用走符号
 * &name，汇编期绑定——gen 期 TVO_OUT 尚未拼入 OUT，烘焙计数必然失准（A4），
 * 且 peephole 删指令会前移标签（cmp_char 44 vs 40 实证）——一律符号发射。 */
static int is_known_fn(const char*name){
    if(fn_label_addr(name)>=0) return 1;
    for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) return 1;
    const char*r=alias_follow(name);
    if(r){ for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),r)) return 1; }
    /* 原型登记名（批次 6.3a：musl `f->write = __stdio_write;` 面——桥原型
     * 已登记 PROTOS，裸名作值=符号发射 &name；跨单元导入链接期解析） */
    for(int k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name)) return 1;
    return 1==0;
}
/* 间接调用目标：把"被调地址"装入 reg。
 * n->s 形如 "f(...)"（直接函数指针调用）或 "(*fp)(...)"（指针解引用）。
 * - 裸名字是已知函数 -> load_imm 其指令下标地址（JAL 的目标值）
 * - (*fp) -> 求值 fp 变量（里面是函数地址） */
static void load_mem(int dst,int base,int off,Type *ty);   /* forward：实现在下；adt 语义优先（C2-e3） */
static void load_off(int dst,int base,int off,Type *ty);   /* 任意偏移（0.1.16） */
static void load_glob(int dst,Global*g);
static void store_off(int src,int base,int off,Type *ty);
/* U2：freg 值域设施的前置声明。定义在文件下游（TRV_FVAL 值域层），但 eval_bin
 * 在此之上就要调用——前置声明让生产面接进 B3-1/2/3b 已验证的发射原语，
 * 不另写一套弱化校验的简化版。签名与下游定义逐字一致。 */
static int facq(void);
static void frel(void);
static int emit_farith_v(const char*op,int fd,int fs1,int fs2);
static int emit_flw_v(const char*op,int fd,int base,int imm);
static int emit_fsw_v(const char*op,int fs,int base,int imm);
static int emit_fcvt_v(const char*op,int rd,int rs1);   /* U3：定义在下值域层，funct 方向硬校验 */
static int emit_fcmp_v(const char*op,int rd,int fs1,int fs2);  /* B4-a：F 比较，rd 整数/fs fval */
static int emit_fcvt_raw(int v,int to_float,int d0);   /* U3：整数寄存器↔TF45 raw 转换，结果落 TPOOL[d0] */
static int emit_fneg_raw(int v,int d0);              /* B4-c：TF45 符号 trit 翻转取负，结果落 TPOOL[d0] */
static int emit_ftruth(int v,int d0);   /* B4-c：浮点真值 a!=+0.0（FEQ），结果落 TPOOL[d0] 整数域 */
static int emit_fincdec(int oldv,int d0,int dec);  /* B4-d：浮点 ++/-- ±1.0，返回新值 */

/* 求值 n，结果放在返回的寄存器里；进入时 TDN=d0，返回后 TDN=d0+1 且结果 = TPOOL[d0] */
/* ===================== 类型推导与左值寻址 ===================== */
static int eval(Node*n);          /* forward */
static void gen_brfalse(Node*c,const char*lbl);   /* forward：定义在 gen_stmt 之前 */
static void gen_brtrue(Node*c,const char*lbl);    /* forward */

/* dst = src * c（c>=2），src 保持不被修改。
 * VM 里一条 MUL 约 70ns、一条 ADD 约 5ns，所以小常量用"加倍累加"展开远快于乘法：
 *   c=3 -> dst=src; dst+=dst; dst+=src        (2 条 ADD)
 *   c=9 -> dst=src; 2x; 4x; 8x; +=src         (4 条 ADD)
 * 调用者必须保证 dst != src（src 是只读的常驻寄存器时尤其重要）。 */
static void mul_const_into(int dst,int src,long long c){
    if(c<0||c>4096){
        fprintf(stderr,"trirv_cc: 内部错误：mul_const_into 常量越界（%lld，成本判定失效）\n",c);
        exit(125);
    }
    emit_ri("ADDI", dst, src, 0);      /* dst = src */
    long long k=1;
    while(k*2<=c){ emit_rr("ADD", dst, dst, dst); k*=2; }
    while(k<c){    emit_rr("ADD", dst, dst, src); k++; }
}
/* 字面量是否真的落在 long long 内（num 是截断值，用 numw 校验） */
static int num_fits_ll(Node*n){ return n->numw==(tri_wide)(long long)n->numw; }
/* 字面量整数取值（用于移位量这类必须是编译期常量的位置）。
 * 顺带折叠一元负号：`-1` 在 AST 里是 N_UN('-', N_NUM)，不折叠就当成变量移位量，
 * 于是 `x << -1` 会静默走运行时路径（按 0 次处理），把 UB 藏起来。 */
static int node_const_int(Node*n,long long*out){
    if(!n) return 0;
    if(n->k==N_NUM&&num_fits_ll(n)){ *out=(long long)n->numw; return 1; }
    if(n->k==N_UN&&n->s&&!strcmp(n->s,"-")&&n->e&&n->e->k==N_NUM&&num_fits_ll(n->e)){
        *out=-(long long)n->e->numw; return 1;
    }
    return 0;
}
/* 展开后是否仍划算（MUL≈70ns vs ADD≈5ns，最多容 12 条） */
static int mul_chain_cost(long long c){
    long long ac=c<0?-c:c;
    /* D1 根因修复（2026-12-08）：旧实现 `n += (int)(ac-k)` 在 3^30 量级把
     * 6.5e13 的余数截断回绕成小值/负值 → 误判 <=12 预算 → mul_const_into 的
     * 余数逐单位循环发射 6.5e13 条 ADD（OUT 无上限 → SIGSEGV/20GB）。
     * 规模守卫 + 余数用 long long 判预算：超阈值直接回通用乘法。 */
    if(ac>4096) return 13;               /* 远超 12 条预算：不展开 */
    int n=1;                             /* 1 条 ADDI 拷贝 */
    long long k=1;
    while(k*2<=ac){ n++; k*=2; }
    if(ac-k>12) return 13;
    n += (int)(ac-k);
    return n;
}
static int fn_is_variadic(const char*name){
    /* 2026-12-04 根修：FNS（本单元定义 + TRVO 导入）优先。旧实现只查
       FNEYS（表建于 tvo_import 之前 → 导入函数永不在表）与原型登记：
       未给原型的变参调用（stdio.h 曾缺 sprintf）被当定参编译、不建 t6
       变参数块 → 被调方 va_list 读到垃圾且无任何诊断（自举 stage1 的
       type_to_string 经 sprintf 产出乱码类型名的直接根因）。 */
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),name)) return symfn_variadic(i);
    for(int i=0;i<CG.NFNRET;i++) if(!strcmp(CG.FNEYS[i],name)){ if(CG.FNVARGS[i]) return 1; break; }
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)) return SYM.PROTVAR[i];
    return 0;
}
/* 被调函数的原型签名（实参个数检查用，仅原型登记表）。返回 1=已知：
   *np=形参数（-1 = `()` 声明，个数未知）、*var=是否变参。 */
static int fn_proto_sig(const char*name,int*np,int*var){
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)){ *np=SYM.PROTNP[i]; *var=SYM.PROTVAR[i]; return 1; }
    return 0;
}
/* 调用点实参个数检查（2026-12-04）。已知签名且非变参时，实参多于形参 =
   调用变参函数却无原型（或约束违例）——旧实现静默丢弃多出的实参；
   实参少于形参 = 被调方读到调用者残留寄存器。两者都是静默错码，改硬报错。
   main 豁免"实参不足"（C 标准允许无参调用 main）。 */
static void call_arity_check(const char*name,int nargs,int line){
    int np=0, var=0;
    int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) break;
    if(k<SYM.NFN){ np=symfn_nparams(k); var=symfn_variadic(k); }
    else if(findloc(name)||global_find(name)) return;   /* fn-ptr 变量被调：无签名 */
    else if(!fn_proto_sig(name,&np,&var)) return;       /* 隐式声明：签名未知 */
    if(np<0||var) return;                  /* 个数未知 / 变参：形参数只是下界 */
    if(!strcmp(name,"main")) return;       /* main 豁免：C 标准允许无参调用；
                                              crt 以 main(argc,argv) 调用 `int main(void)`
                                              声明的程序也是通行写法（cc/crt.c） */
    if(nargs>np)
        fprintf(stderr,"L%d: error: too many arguments to function '%s' (%d > %d)——"
                       "调用变参函数必须先声明带 ... 的原型\n",line,name,nargs,np);
    else if(nargs<np)
        fprintf(stderr,"L%d: error: too few arguments to function '%s' (%d < %d)\n",
                       line,name,nargs,np);
    else return;
    exit(2);
}
static void fnret_add(Node*f){
    GROW(CG.FNRETS,CG.CAPFNRET,CG.NFNRET,char*);
    GROW(CG.FNVARGS,CG.CAPFNVARGS,CG.NFNRET,int);
    GROW(CG.FNEYS,CG.CAPFNEYS,CG.NFNRET,char*);
    { Type **na=(Type**)realloc(CG.FNRET_ADT,sizeof(Type*)*(size_t)CG.CAPFNRET);
      if(!na){ fprintf(stderr,"trirv_cc: out of memory（函数返回类型表）\n"); exit(125); }
      CG.FNRET_ADT=na; }
    CG.FNRETS[CG.NFNRET]=f->fx->rettype;
    CG.FNVARGS[CG.NFNRET]=f->fx->variadic;
    CG.FNEYS[CG.NFNRET]=f->s;
    CG.FNRET_ADT[CG.NFNRET]=f->fx->ret_adt;
    CG.NFNRET++;
}
/* type_from_ty_string 已删（桥接清零批）：N_VAR 的语义类型自 C1-2 起按构造恒有；
 * 当年的 wrapper 是为绕 stage1 的实参求值异常与 parse_decl ADT 丢失——两条根因都已根治。 */
static int type_is_tint_t(Type*t){
    if(!t) return 0;
    { TypeKind k=type_kind(t); return k==TY_TINT||k==TY_TBOOL; }
}
static int type_is_uint_t(Type*t){
    /* 四种无符号整型（char 系不计——旧口径 uchar 不是无符号运算上下文） */
    if(!t) return 0;
    { TypeKind k=type_kind(t);
      if(k==TY_BITINT) return !t->bit_signed;
      return k==TY_UINT||k==TY_ULONG||k==TY_ULLONG||k==TY_USHORT; }
}
static int type_is_ptr_t(Type*t){
    return t && type_kind(t)==TY_PTR;
}
static int type_is_rec_t(Type*t){
    if(!t) return 0;
    { TypeKind k=type_kind(t); return k==TY_STRUCT||k==TY_UNION; }
}
/* B4-d：算术标量类型——C 6.5.16.2 要求复合赋值的两个操作数都是算术类型
 * （或左值是指针、右值是整数）。整数种类、三种浮点、枚举、_BitInt 与三值整数在内；
 * 指针 / 数组 / 聚合体 / 函数 / 复数载体 / 不透明类型都不算。放行复合赋值时两操作数
 * 都要过这一条：`p += 1.0`、`a += p`、`s /= 2.0` 在 HEAD 上被整体拦截拒绝，
 * 只按运算符放行会让它们编译通过并静默算成垃圾值。 */
static int type_is_arith_scalar(Type *t){
    if(!t) return 0;
    TypeKind k=type_kind(t);
    return (k>=TY_BOOL&&k<=TY_LDOUBLE)||k==TY_ENUM||k==TY_BITINT
        ||k==TY_TINT||k==TY_TINT2||k==TY_TBOOL;
}
/* P1.5：表达式类型的唯一视图。addr_of/表达式 load/全局 load-store/
 * 一元与二元运算的类型判定均走本函数；字符串 expr_type 已删除。 */
/* C 法可修改左值（2026-12-05）：赋值/复合赋值/++/-- 的目标须为左值形态
 * （变量/下标/成员/解引用）且非数组。此前不查——a + b = 5、f() = 7、
 * (a * 2)++、数组整体赋值均被静默编过（tri-tcc 拒绝）；cpp 前端降级文本
 * 一旦拼接出错也靠这里兜底。const 写保护仍未做（const 解析后丢弃）。 */
static void require_lvalue(Node*n,int line){
    int ok = n && (n->k==N_VAR || n->k==N_INDEX || n->k==N_MEMBER || n->k==N_DEREF);
    {   /* C23 constexpr 对象是只读的（10.37.3）；const 的写保护本编译器不追踪，
          但 constexpr 的值进了常量表——放行赋值会让后续常量折叠读到旧值。 */
        tri_wide cv;
        if(ok && n->k==N_VAR && cexpr_find(n->s,&cv)){
            fprintf(stderr,"L%d: error: assignment of read-only location '%s' (constexpr object)\n",
                    line,n->s?n->s:"?");
            exit(1);
        }
    }
    Type *t = ok ? expr_type_adt(n) : NULL;
    if(ok && t && (type_kind(t)==TY_ARRAY || type_kind(t)==TY_FUNC)) ok = 0;
    if(!ok){
        fprintf(stderr,"L%d: error: lvalue required as assignment/increment target\n",line);
        exit(2);
    }
}
/* 定义过的函数的返回类型（语义，M2-3a B2）：返回函数指针且签名已知时是「指向函数的指针」 */
static Type *fn_ret_adt(const char *name){
    for(int i=0;i<CG.NFNRET;i++) if(!strcmp(CG.FNEYS[i],name)) return CG.FNRET_ADT[i];
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),name)&&symfn_ret_adt(i)) return symfn_ret_adt(i);   /* 解析期：定义即可查；TRVO 导入单元的 fx->ret_adt 为空，落到原型表 */
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)) return SYM.PROTRET_ADT[i];
    return NULL;
}
/* 函数 name 第 i 个形参的语义类型（fsem 传参转换检查用）；定义与原型都查。 */
static Type *fn_param_adt_now(const char *name,int i){
    int k;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)&&symfn_ptypes_adt(k)) return i<symfn_nparams(k)?symfn_ptypes_adt(k)[i]:NULL;   /* 导入单元的 ptypes_adt 为空，落到原型表 */
    for(k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name))
        return (SYM.PROTNP[k]>=0&&i<SYM.PROTNP[k]&&SYM.PROTPT_ADT[k])?SYM.PROTPT_ADT[k][i]:NULL;
    return NULL;
}
/* 调用点的被调函数类型（带签名）；NULL = 直接调用、或被调对象的类型里没有签名（强转过的指针等）。
 * 间接调用的目标节点原样挂在 n->e（含解引用那一层——函数指称 *fp 的类型就是函数）；裸名字是被调的
 * 函数指针变量（局部 / 形参 / 全局）。局部变量、形参、成员、全局的语义类型自 B1 起带签名。
 * 解析期查不到（局部变量表还没建）——返回 NULL，调用方回落到按名字查返回类型串的老路。 */
static Type *call_fn_type(Node *n){
    Type *t=NULL;
    if(!n||n->k!=N_CALL) return NULL;
    if(n->cx->fty) return n->cx->fty;
    if(n->e) t=expr_type_adt(n->e);
    else {
        LocVar *v=findloc(n->s);
        if(v) t=v->adt;
        else { Global *g=global_find(n->s); if(g) t=g->adt; }
        /* B4-e：解析期语义走查时 LOC 还没建（findloc 为空）——局部变量 / 形参的
         * 函数指针签名在 ptype 可见性表里；不查这里，签名已知的间接调用在 fsem
         * 阶段仍被当成「签名缺失」而拒绝。 */
        if(!t) t=ptype_find_adt(n->s);
    }
    if(!t) return NULL;
    if(type_kind(t)==TY_PTR) t=type_base(t);
    return type_kind(t)==TY_FUNC ? t : NULL;
}
/* 被调的返回语义类型（M3-3b B2）：签名已知取函数类型登记的，否则按名字查（直接调用 / 原型），
 * 都没有 = NULL。sret 判定与返回缓冲尺寸都走它。 */
static Type *call_ret_adt(Node *n){
    Type *ft=call_fn_type(n);
    return ft?type_ret(ft):fn_ret_adt(n->s);
}
/* B4-e：调用点第 i 个形参的语义类型。签名已知（函数指针 / 原型 / 定义）优先取签名，
 * 其次按名字查定义与原型；NULL = 个数未知或签名缺失（变参多出的实参、无原型调用）。
 * 实参整浮转换的判据与代码生成共用这一个入口。 */
static Type *call_param_adt(Node *n,int i){
    Type *ft=call_fn_type(n);
    if(ft){ int np=type_nparams(ft); if(np>=0&&i<np) return type_param(ft,i); }
    return fn_param_adt_now(n->s,i);
}
/* DEF-COND-TYPE-01：条件表达式两臂的整数提升（C23 6.3.1.1）——bool/char 系/short/enum
 * 先提升为 int，再做常用算术转换；不提升时 type_usual_arith(char,char) 会退回 char，
 * 与 C 的「char 两臂结果是 int」不符。位精度与 tint 系不在此列（各有既定语义）。 */
static Type *cond_arm_type(Type *t){
    if(!t) return t;
    int k=type_kind(t);
    if(k==TY_BOOL||k==TY_CHAR||k==TY_SCHAR||k==TY_UCHAR||
       k==TY_SHORT||k==TY_USHORT||k==TY_ENUM)
        return type_basic(CX.types,TY_INT);
    return t;
}
/* B6：表达式的类型计算（纯函数，不读缓存）。expr_type_adt 在它外面套缓存检查。 */
static Type *expr_type_calc(Node*n){
    Type *t;
    switch(n->k){
    case N_NUM: {
        /* U1-1：浮点字面量（s 挂 TRV_FLT_MARK="F"）→ 浮点类型。默认 double（C 约定无后缀为 double）。 */
        if(n->s&&!strcmp(n->s,TRV_FLT_MARK)) return type_basic(CX.types,TY_DOUBLE);
        /* 整型字面量后缀（2026-12-05）：L→long、LL→long long；U 组合为对应无符号。
         * 本 ABI 各整型同宽（9 tryte）——区分只为 _Generic/typeof 的类型标识。 */
        const char*suf=n->s;
        int hasL=0,ll=0,u=0;
        for(;suf&&*suf;suf++){ if(*suf=='l'||*suf=='L'){ hasL=1; if(suf[1]=='l'||suf[1]=='L') ll=1; } else u=1; }
        if(ll) return type_basic(CX.types,u?TY_ULLONG:TY_LLONG);
        if(hasL) return type_basic(CX.types,u?TY_ULONG:TY_LONG);
        if(u) return type_basic(CX.types,TY_UINT);
        return type_basic(CX.types,TY_INT);
    }
    case N_STR: return type_ptr(CX.types,type_basic(CX.types,TY_CHAR),0);
    case N_CAST: case N_COMPOUND:
        /* 强转 / 复合字面量的目标类型：解析期按构造存进 cx->fty（桥接清零批）。
           解析失败（目标没建成）返回 NULL——出错语句本就被毒化丢弃。 */
        return (n->cx&&n->cx->fty)?n->cx->fty:NULL;
    case N_SIZEOF: return type_basic(CX.types,TY_INT);
    case N_VAR: {
        LocVar*v=findloc(n->s);
        if(v) return v->adt;                  /* 语义类型按构造恒有（桥接清零批）；空 = 让调用方按未知处理 */
        {   /* 解析期可见性表（2026-12-05）：gen 期之前的局部变量/形参类型。先于全局查——块内同名局部
              遮蔽全局（此前全局抢先命中，遮蔽时拿到的是全局的类型）。gen 期本表恒空，顺序无影响。 */
            { Type *pa=ptype_find_adt(n->s);
              if(pa) return pa; }                 /* 解析期可见性表：语义类型按构造随名登记（桥接清零批） */
        }
        { Global*g=global_find(n->s);
          if(g) return g->adt; }
        return type_basic(CX.types,TY_INT);
    }
    case N_INDEX: {
        Type *bt=expr_type_adt(n->l);
        if(!bt) return type_basic(CX.types,TY_INT);
        if(type_kind(bt)==TY_ARRAY) return type_base(bt);
        return type_base(bt);
    }
    case N_MEMBER: {
        Type *bt=expr_type_adt(n->l);
        if(n->arrow&&bt) bt=type_base(bt);
        if(bt){
            TypeStruct *sd=type_struct_info(bt);
            if(sd){
                for(int i=0;i<sd->nfields;i++)
                    if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s))
                        return sd->fields[i].type?sd->fields[i].type
                               :type_basic(CX.types,TY_INT);
            }
        }
        return type_basic(CX.types,TY_INT);
    }
    case N_DEREF: {
        Type *bt=expr_type_adt(n->e);
        return bt?type_base(bt):NULL;
    }
    case N_ADDR: {
        Type *bt=expr_type_adt(n->e);
        return bt?type_ptr(CX.types,bt,0):NULL;
    }
    case N_ASSIGN: case N_PREINC: return expr_type_adt(n->k==N_ASSIGN?n->l:n->e);
    case N_POSTINC: return expr_type_adt(n->e);
    case N_CALL: {
        /* 被调签名已知（经函数指针）→ 返回类型的语义类型；直接调用返回函数指针 → 带签名的指针类型
         * （pick(0)(4) 这类调用结果再被调用时才有返回类型可查）；其余按返回类型串取 */
        Type *ft=call_fn_type(n);
        if(ft) return type_ret(ft);
        {   Type *ra=fn_ret_adt(n->s);
            if(ra) return ra; }
        return type_basic(CX.types,TY_INT);   /* 没登记过名字 = 隐式声明（C89 默认 int） */
    }
    case N_UN:
        if(n->e && !strcmp(n->s,"~")){
            Type *bt=expr_type_adt(n->e);
            if(bt&&(type_kind(bt)==TY_TINT||type_kind(bt)==TY_TBOOL)) return bt;
        }
        /* B4-c：一元负 `-` 的结果类型 = 操作数类型（C 6.5.3.3 提升；TriRV
         * 标量等宽，double -a 的结果仍是 double）。恒 int 曾令 (int)(-a)
         * 的 eval_cast 判 ef=0 走整→整直通，raw 未 f2i（t04 实证）。 */
        if(n->e && !strcmp(n->s,"-")){
            Type *bt=expr_type_adt(n->e);
            if(bt&&type_is_float_t(bt)&&!type_is_complex_t(bt)) return bt;
        }
        return type_basic(CX.types,TY_INT);
    case N_BIN: {
        if(!strcmp(n->s,",")) return expr_type_adt(n->r);     /* 逗号表达式：类型取右操作数 */
        /* DEF-FCMP-TYPE-01：关系/相等/逻辑与/逻辑或的结果类型恒为 int（C23 6.5.8 / 6.5.9 /
         * 6.5.13 / 6.5.14），与操作数是否浮点无关。此前落到下面的 type_usual_arith：
         * double 上的 a==b 被标成 double，`int r=(a==b)` 再把 0/1 当 TF45 raw 截断成 0。 */
        if(!strcmp(n->s,"<")||!strcmp(n->s,">")||!strcmp(n->s,"<=")||
           !strcmp(n->s,">=")||!strcmp(n->s,"==")||!strcmp(n->s,"!=")||
           !strcmp(n->s,"&&")||!strcmp(n->s,"||"))
            return type_basic(CX.types,TY_INT);
        Type *lt=expr_type_adt(n->l), *rt=expr_type_adt(n->r);
        if(!strcmp(n->s,"&")||!strcmp(n->s,"|")){
            if(type_is_tint_t(lt)&&type_is_tint_t(rt)){
                if(type_kind(lt)==TY_TINT||type_kind(rt)==TY_TINT)
                    return type_basic(CX.types,TY_TINT);
                return type_basic(CX.types,TY_TBOOL);
            }
        }
        if(!strcmp(n->s,"+")||!strcmp(n->s,"-")){
            if(lt&&type_kind(lt)==TY_PTR&&rt&&type_kind(rt)!=TY_PTR) return lt;
            if(rt&&type_kind(rt)==TY_PTR&&lt&&type_kind(lt)!=TY_PTR) return rt;
            if(lt&&type_kind(lt)==TY_ARRAY)
                return type_ptr(CX.types,type_base(lt),0);
        }
        t=type_usual_arith(CX.types,lt,rt);
        return t?t:type_basic(CX.types,TY_INT);
    }
    case N_IF: {  /* DEF-COND-TYPE-01：结果类型 = 两臂的常用算术转换 */
        /* 恒 int 曾让 _Generic(c?x:y, double:…) 读错支，并让 (c?a:b)+1.0 把
         * TF45 raw 当整数做 i2f 换算（B4.5-a 探针）。指针两臂取该指针；数组先行退化；
         * 复数两臂保留复数载体；其余按整数提升后的常用算术转换。 */
        Type *lt=cond_arm_type(expr_type_adt(n->then));
        Type *rt=cond_arm_type(expr_type_adt(n->els));
        if(lt&&type_is_complex_t(lt)) return lt;
        if(rt&&type_is_complex_t(rt)) return rt;
        if(lt&&type_kind(lt)==TY_ARRAY) lt=type_ptr(CX.types,type_base(lt),0);
        if(rt&&type_kind(rt)==TY_ARRAY) rt=type_ptr(CX.types,type_base(rt),0);
        if(lt&&rt){
            if(type_kind(lt)==TY_PTR) return lt;
            if(type_kind(rt)==TY_PTR) return rt;
            Type *u=type_usual_arith(CX.types,lt,rt);
            if(u) return u;
        }
        return lt?lt:(rt?rt:type_basic(CX.types,TY_INT));
    }
    default: return type_basic(CX.types,TY_INT);
    }
}
/* B6：表达式类型入口。记忆化窗口只在代码生成期（gen_stmt 递归里，CG.TY_ANNOT 置位）：
 * 首次计算发生在 CUR_SCOPE 已逐块就位的时点，结果与不缓存逐次重算逐字节一致；解析期
 * 不缓存——那时局部变量表还没建，N_VAR 落到可见性表 / 全局反推，答案会被字符串冻结。
 * 预标注遍历试过一版：findloc_at 按「变量作用域是否在查询作用域祖先链上」判可见，
 * 函数层的遍历看不到块内局部（struct S L; L.hi 被算成 int），已撤。 */
static Type *expr_type_adt(Node*n){
    if(!n) return type_basic(CX.types,TY_INT);
    if(n->k==N_ERR) return kTypeError;   /* S4：毒化表达式 */
    if(n->ty) return n->ty;
    Type *t=expr_type_calc(n);
    if(CG.TY_ANNOT) n->ty=t;
    return t;
}
/* W2.4-①b：AST 类型预标注阶段（HIR 前端准入/降低的显式输入契约）。
 * 在 gen_func 进入 IR 路径前、CG.TY_ANNOT=1 的窗口内走一遍语句/表达式树，按词法作用域把每个
 * 表达式节点的权威类型写进已有 Node.ty 槽；此后 HIR 准入/降低族只读 ast_node_ty，不再各自
 * 调 expr_type_adt。作用域切换与 gen_stmt/collect_decls 同律（块/switch/for），故结果与原惰性
 * 计算同源；HIR/发射器 ABI 不变（不增字段、不改 HirNode）。 */
static void ast_annot_stmt(Node *n, int scope);
static void ast_annot_expr(Node *n, int scope){
    int saved;
    if(!n) return;
    saved=CG.CUR_SCOPE; CG.CUR_SCOPE=scope;
    if(n->k!=N_ERR) (void)expr_type_adt(n);   /* 唯一写点仍是 expr_type_adt 的 TY_ANNOT 缓存 */
    switch(n->k){
    case N_NUM: case N_STR: case N_VAR: case N_ERR: break;
    case N_BIN: case N_ASSIGN: case N_INDEX:
        ast_annot_expr(n->l,scope); ast_annot_expr(n->r,scope); break;
    case N_UN: case N_CAST: case N_DEREF: case N_ADDR: case N_SIZEOF:
    case N_PREINC: case N_POSTINC: case N_VAARG: case N_VASTART: case N_VAEND:
        ast_annot_expr(n->e,scope); break;
    case N_CALL:
        ast_annot_expr(n->e,scope);
        if(n->cx) for(int i=0;i<n->cx->nargs;i++) ast_annot_expr(n->cx->args[i],scope);
        break;
    case N_MEMBER:
        ast_annot_expr(n->l,scope); break;
    case N_IF:
        ast_annot_expr(n->cond,scope); ast_annot_expr(n->then,scope); ast_annot_expr(n->els,scope); break;
    case N_INITLIST:
        if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_annot_expr(n->lx->items[i],scope);
        break;
    case N_COMPOUND:
        ast_annot_expr(n->e,scope); break;
    default: break;
    }
    /* for-init/step 的逗号链与 N_BIN 逗号链挂 els（不是 N_IF 的 else 臂——那条已在上面）；
     * 漏走会把链上后续节点的 Node.ty 留空，HIR 成员/运算判据回退。 */
    if(n->els && n->k!=N_IF) ast_annot_expr(n->els,scope);
    CG.CUR_SCOPE=saved;
}
static void ast_annot_stmt(Node *n, int scope){
    int saved;
    if(!n) return;
    saved=CG.CUR_SCOPE;
    if(n->k==N_BLOCK){
        if(n->scope) scope=n->scope;
        CG.CUR_SCOPE=scope;
        if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_annot_stmt(n->lx->items[i],scope);
        CG.CUR_SCOPE=saved;
        return;
    }
    CG.CUR_SCOPE=scope;
    switch(n->k){
    case N_DECL:
        if(n->dx){
            for(int i=0;i<n->dx->ndecls;i++){
                ast_annot_expr(n->dx->dinit?n->dx->dinit[i]:NULL,scope);
                if(n->dx->dvla_dims) for(int d=0;d<n->dx->dvla_ndims[i];d++)
                    ast_annot_expr(n->dx->dvla_dims[i][d],scope);
            }
        }
        break;
    case N_EXPR: ast_annot_expr(n->expr,scope); break;
    case N_RETURN: ast_annot_expr(n->expr,scope); break;
    case N_IF:
        ast_annot_expr(n->cond,scope); ast_annot_stmt(n->then,scope); ast_annot_stmt(n->els,scope); break;
    case N_WHILE: case N_DOWHILE:
        ast_annot_expr(n->cond,scope); ast_annot_stmt(n->stmt,scope); break;
    case N_FOR: {
        int fs=n->scope?n->scope:scope;
        CG.CUR_SCOPE=fs;
        if(n->init){ if(n->init->k==N_DECL) ast_annot_stmt(n->init,fs); else ast_annot_expr(n->init,fs); }
        ast_annot_expr(n->cond,fs); ast_annot_expr(n->step,fs); ast_annot_stmt(n->stmt,fs);
        break; }
    case N_SWITCH: {
        int ss=n->scope?n->scope:scope;
        ast_annot_expr(n->cond,scope);
        if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_annot_stmt(n->lx->items[i],ss);
        break; }
    default: break;
    }
    CG.CUR_SCOPE=saved;
}
/* HIR 准入/降低只读缓存；annotation 阶段保证 HIR 路径看到的节点均已填 Node.ty。
 * NULL / N_ERR 保留 expr_type_adt 的既有边界语义（NULL 操作数落 int，毒化节点返回错误类型）。 */
static Type *ast_node_ty(Node *n){
    if(!n) return type_basic(CX.types,TY_INT);
    if(n->k==N_ERR) return kTypeError;
    return n->ty;
}
/* U2：复数 re/im 分量是「类型视图 double、存储实为 9-tryte 整数载荷」的既有 ABI
 * （_Complex 逐分量加减走 complex_bin_into 的整数 ADD/SUB，已由 P5 契约钉死）。
 * 若把含分量的表达式当 TF45 raw 接进 F 算术，便会静默错编——复数正例实测
 * `(int)(__real__ c*10 + __imag__ c)` 从 46 塌成 0。这里在 F 分派入口整棵子树排除。 */
static int expr_has_cx_part(Node*n){
    if(!n) return 0;
    if(n->k==N_MEMBER && is_cx_part(n)) return 1;
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(expr_has_cx_part(all[i])) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(expr_has_cx_part(n->lx->items[i])) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(expr_has_cx_part(n->cx->args[i])) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(expr_has_cx_part(n->dx->dinit[i])) return 1;
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(expr_has_cx_part(n->dx->dvla_dims[i][d])) return 1;
    return 0;
}
/* U2：本函数是否含「同类型浮点四则」——决定 gen_func 是否为 raw↔freg 搬运预留
 * TRV_FVAL_CAP 个 9-tryte 栈槽。判据与 eval_bin 的 F 分派同源（左右操作数都是
 * float、op ∈ + - * /）：漏判会让搬运写出帧外，误判只多占帧、不改语义。
 * 帧大小先于代码生成确定，故在布局前先走一遍 AST；递归形状沿用 call_argblk_walk。 */
static int is_float_arith_op(const char*op){
    static const char* const A[]={"+","-","*","/"};
    for(int i=0;i<4;i++) if(!strcmp(op,A[i])) return 1;
    return 0;
}
/* B4-a：关系比较算子（值上下文与条件上下文共用），与 is_float_arith_op 对称。 */
static int is_float_cmp_op(const char*op){
    static const char* const C[]={"<",">","<=",">=","==","!="};
    for(int i=0;i<6;i++) if(!strcmp(op,C[i])) return 1;
    return 0;
}
/* B4-b：浮点真值/比较真实支持判据（fsem 放行与 gen_brfalse/gen_brtrue 共用）。
 * opt=NULL：裸真值，单操作数 lt 是浮点标量即可；
 * opt 非 NULL：关系比较，opt 是六比较算子且至少一侧浮点标量；
 * 复数分量、指针、数组、聚合体一律不支持（C 约束或 ABI 未覆盖）。 */
static int float_truth_ok(const char*opt,Type*lt,Type*rt){
    if(opt){
        if(!is_float_cmp_op(opt)) return 0;
        if(!lt||!rt) return 0;
        if(type_is_complex_t(lt)||type_is_complex_t(rt)) return 0;
        int lk=type_kind(lt),rk=type_kind(rt);
        if(lk==TY_PTR||lk==TY_ARRAY||rk==TY_PTR||rk==TY_ARRAY) return 0;
        return type_is_float_t(lt)||type_is_float_t(rt);
    }
    if(!lt||type_is_complex_t(lt)) return 0;
    int k=type_kind(lt);
    if(k==TY_PTR||k==TY_ARRAY) return 0;
    return type_is_float_t(lt);
}
static int node_truth_ok(Node*n){ return float_truth_ok(NULL, expr_type_adt(n), NULL); }
static int float_slot_node_need(Node*n){
    int float_conv_slot_seen=0;
    if(!n) return 0;
    if(n->k==N_BIN && is_float_arith_op(n->s) && !expr_has_cx_part(n)
       && type_is_float_t(expr_type_adt(n->l))
       && type_is_float_t(expr_type_adt(n->r))) float_conv_slot_seen=1;
    /* U3：混合类型算术（一侧 float 一侧 int）也需搬运槽；锚点名供锁判据定位。 */
    if(n->k==N_BIN && is_float_arith_op(n->s) && !expr_has_cx_part(n)){
        int lf=type_is_float_t(expr_type_adt(n->l)), rf=type_is_float_t(expr_type_adt(n->r));
        if(lf!=rf) float_conv_slot_seen=1;
    }
    /* B4-a：浮点关系比较需 FLW 把两个 TF45 raw 搬进 freg（同算术），漏判则
     * FSPILL_OFF=-1 帧外写。混合类型（一侧整数）还要 FCVT.F 的搬运槽。 */
    if(n->k==N_BIN && is_float_cmp_op(n->s) && !expr_has_cx_part(n)){
        int lf=type_is_float_t(expr_type_adt(n->l)), rf=type_is_float_t(expr_type_adt(n->r));
        if(lf||rf) float_conv_slot_seen=1;
    }
    /* B4-d: 浮点 ++/--（emit_fincdec 借 freg 搬 raw）漏判则 FSPILL_OFF=-1 帧外写。
     * 与 B4-a 比较判据同口径，带浮点类型判据。复合赋值不另设捷径：同类型浮点由下方递归进
     * N_BIN 的算术判据覆盖、整浮混合由 B4-0 的赋值判据覆盖；曾按运算符置位的捷径让每个
     * 含整数 += 的函数都多占一个 F 槽、帧布局变化，差分恒等实测 5 个目标文件变不同。 */
    if((n->k==N_PREINC||n->k==N_POSTINC) && !expr_has_cx_part(n->e)
       && n->e && type_is_float_t(expr_type_adt(n->e))) float_conv_slot_seen=1;
    /* B4-c：裸真值/`!`/一元负走 emit_ftruth（FEQ 借 freg 搬 raw）/emit_fneg_raw
     *（BGEU 分支读 raw），漏判则 FSPILL_OFF=-1 帧外写。与 B4-a 比较判据同口径。 */
    if(n->k==N_UN && (!strcmp(n->s,"!")||!strcmp(n->s,"-")) && !expr_has_cx_part(n)
       && node_truth_ok(n->e)) float_conv_slot_seen=1;
    /* B4-c：裸真值节点本身（if/while/for/do/三目的浮点 cond 经 gen_brfalse 的
     * emit_ftruth FEQ 借 freg 搬 raw）——节点本身浮点即占槽。 */
    if(node_truth_ok(n) && !expr_has_cx_part(n)) float_conv_slot_seen=1;
    if(n->k==N_BIN && (!strcmp(n->s,"&&")||!strcmp(n->s,"||")) && !expr_has_cx_part(n)){
        if(node_truth_ok(n->l) && node_truth_ok(n->r)) float_conv_slot_seen=1;
    }
    /* U3：显式整浮强转 / 标量转换目标也需搬运槽（如只有 (int)1.5、无算术的函数）。 */
    if(n->k==N_CAST && !expr_has_cx_part(n)){
        Type*ce=expr_type_adt(n->e); Type*ct=expr_type_adt(n);
        int ef=ce?type_is_float_t(ce):0, tf=ct?type_is_float_t(ct):0;
        if(ef!=tf) float_conv_slot_seen=1;
    }
    /* B4-0 bug B：赋值语句整浮转换（i=a / a=i）需 F 搬运槽——变量快路径也在
     * eval_store 存前调 emit_fcvt_raw。漏判则 FSPILL_OFF=-1、写出帧外（U2 同类硬错）。 */
    if(n->k==N_ASSIGN && n->l && n->r && !expr_has_cx_part(n)){
        int lf=type_is_float_t(expr_type_adt(n->l)), rf=type_is_float_t(expr_type_adt(n->r));
        if(lf!=rf) float_conv_slot_seen=1;
    }
    /* B4-e：return 的整浮转换（N_RETURN 发射 emit_fcvt_raw）需 F 搬运槽。
     * 返回类型在 gen_func 里于本 walk 之前设定（CG.FUNC_RET_ADT）。 */
    if(n->k==N_RETURN && n->expr && CG.FUNC_RET_ADT && !CG.FUNC_RET_BOOL
       && !expr_has_cx_part(n->expr)
       && type_is_float_t(expr_type_adt(n->expr))!=type_is_float_t(CG.FUNC_RET_ADT))
        float_conv_slot_seen=1;
    /* B4-e：调用实参的整浮转换（eval_call 慢路径 emit_fcvt_raw）需 F 搬运槽。
     * 判据与 fsem / eval_call 共用 float_conv_ok（含 _Bool 真值以外的标量转换）。 */
    if(n->k==N_CALL && n->cx)
        for(int i=0;i<n->cx->nargs;i++){
            Node*arg=n->cx->args[i]; Type*pa=call_param_adt(n,i);
            if(pa&&arg&&!expr_has_cx_part(arg)&&float_conv_ok(arg,NULL,NULL,pa)){
                float_conv_slot_seen=1; break;
            }
        }
    /* B4-e：三目两臂的整浮转换（eval 的 N_IF 发射 emit_fcvt_raw）需 F 搬运槽。
     * 语句 if 的 expr_type_adt 不是浮点、两臂是语句，float_conv_ok 恒 0，不误置位。 */
    if(n->k==N_IF && n->then && n->els){
        Type*rt=expr_type_adt(n);
        if(rt&&(float_conv_ok(n->then,NULL,NULL,rt)||float_conv_ok(n->els,NULL,NULL,rt)))
            float_conv_slot_seen=1;
    }
    /* U3：浮点字面量参与（如 int a=1.0 的声明初始化、a=1.0 赋值）——
     * 这些节点在代码生成期可能触发 FCVT；误判只多占帧，漏判会写出帧外。 */
    if(n->k==N_NUM && n->s && !strcmp(n->s,TRV_FLT_MARK)) float_conv_slot_seen=1;
    /* U4-a：声明初始化的整浮转换（double a=...; __tbool b=a; char c=a）——
     * 初值是变量（N_VAR）而非字面量时上面的 N_NUM 判据抓不到，gen_init_at
     * 会按 expr_type_adt 判差异后调 emit_fcvt_raw。此处按声明目标类型与初值
     * 浮点性差异置位，宁可多占帧不漏判（漏判写出帧外是 U2 实测过的硬错）。 */
    if(n->k==N_DECL && n->dx && n->dx->dinit && n->dx->dtypes_adt)
        for(int i=0;i<n->dx->ndecls;i++){
            Node*ini=n->dx->dinit[i]; Type*tt=n->dx->dtypes_adt[i];
            if(!ini||!tt) continue;
            int ef=type_is_float_t(expr_type_adt(ini)), tf=type_is_float_t(tt);
            if(ef!=tf){ float_conv_slot_seen=1; break; }
        }
    return float_conv_slot_seen;
}
/* ---- _BitInt(N) 运行期回绕（2026-12-05）----
 * d 里是任意 45-trit 整数。常数不得走 SCRATCH（load_imm128 多段自覆写），用双临时。 */
/* 任意整数 → 原始位型：d = d mod 2^N（C 余数符号同被除数），负则 +2^N */
static void bitint_to_raw(int d,int n){
    int save=CG.TDN; int t=tacq(); int u=tacq();
    load_imm128(t,bitint_pow2(n));
    emit_rr("REM", d, d, t);
    emit_ri("SLTI", u, d, 0);             /* u = d < 0 */
    emit_rr("MUL", u, u, t);
    emit_rr("ADD", d, d, u);
    CG.TDN=save;
}
/* 任意整数 → 0..m−1（floor mod）。REM 是截断余数（负值保持负号），
 * 所以负时要补一个 m。常数走双临时，SCRATCH 不参与（load_imm 多段自覆写）。 */
static void mod_floor_imm(int d,long long m){
    int save=CG.TDN; int t=tacq();
    load_imm(t,m);
    emit_rr("REMU", d, d, t);             /* 无符号余数 = floor mod（负值按 3^45−v 解释，结果仍 0..m−1） */
    CG.TDN=save;
}
/* 原始位型（0..2^N−1）→ 有符号数学值：d ≥ 2^(N−1) 则减 2^N */
static void bitint_sign_extend(int d,int n){
    int save=CG.TDN; int t=tacq(); int u=tacq();
    load_imm128(t,bitint_pow2(n-1));
    emit_ri("ADDI", u, t, -1);            /* u = 2^(N−1) − 1 */
    emit_rr("SLTU", u, u, d); /* u = (2^(N−1)−1) < d */
    emit_rr("MUL", u, u, t);
    emit_rr("ADD", u, u, u);  /* u = (d ≥ half) · 2^N */
    emit_rr("SUB", d, d, u);
    CG.TDN=save;
}
/* 任意整数 → _BitInt(N) 规范值（cast / return 用） */
static void bitint_canon(int d,int n,int sgnd){
    bitint_to_raw(d,n);
    if(sgnd) bitint_sign_extend(d,n);
}
/* 两个位精度操作数的常用算术转换结果类型（C23 6.3.1.8）：同号取宽者、同宽异号取无符号、
 * 异号异宽取宽者（有符号者更宽时它能表示全部无符号值 → 有符号；否则无符号）。
 * 只有当**两个**操作数都是位精度类型时才返回非 NULL——与标准整型混合时，本目标的
 * int（45-trit）能表示全部 _BitInt(≤64) 的值，按 int 运算，无需回绕。
 * 运算结果必须回绕到该类型：`_BitInt(4) x=5,y=6; x+y` 是 −5 不是 11（位精度整数
 * 不做整型提升——clang/gcc/tri-tcc 同此口径）。 */
static Type*bitint_result_t(Type*a,Type*b){
    int wa,wb,sa,sb,w,s;
    if(!a||!b||type_kind(a)!=TY_BITINT||type_kind(b)!=TY_BITINT) return NULL;
    wa=type_bit_width(a); wb=type_bit_width(b); sa=a->bit_signed; sb=b->bit_signed;
    if(sa==sb){ w=wa>=wb?wa:wb; s=sa; }
    else if(wa==wb){ w=wa; s=0; }
    else if((!sa&&wa>wb)||(!sb&&wb>wa)){ w=wa>wb?wa:wb; s=0; }
    else { w=wa>wb?wa:wb; s=1; }
    return type_bitint(CX.types,w,s);
}
/* 左值是 _BitInt 时，把"刚存进去的值"所在寄存器规范化成数学值——赋值/自增表达式的值
 * 是赋值后对象的值（C23 6.5.16p3），存进去的是原始位型，表达式里要拿到的却是 −7 而非 9。 */
static void bitint_canon_t(Type *ty,int d){
    if(ty&&type_kind(ty)==TY_BITINT) bitint_canon(d,type_bit_width(ty),ty->bit_signed);
}
/* `_Bool` 左值的赋值 / 前置自增，其表达式值 = 归一后的对象值（C 6.5.16p3：赋值的值是
 * 左值在赋值后的值）。v 可能是常驻寄存器（右侧是寄存器变量）——不能就地改，先拷进临时。 */
static int bool_canon_value(Type *ty,int v){
    if(!ty||type_kind(ty)!=TY_BOOL) return v;
    if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI", c, v, 0); v=c; }
    emit_rr("SLTU", v, ZERO, v);
    return v;
}
/* auto 语义判定（C3）：TY_OPAQUE(auto)（parse_type_adt 2477 按构造给出）；同 is_va_list_t 口径 */
static int is_auto_t(Type *t){ return t&&type_kind(t)==TY_OPAQUE&&!strcmp(type_opaque_name(t),"auto"); }
/* va_list 语义判定（C3）：TY_OPAQUE(va_list)——ty_strcmp 误计修正的语义侧（吃 Type* 不吃串） */
static int is_va_list_t(Type *t){ return t&&type_kind(t)==TY_OPAQUE&&!strcmp(type_opaque_name(t),"va_list"); }
/* 合成槽规范单例（C2-e3b）：编译器自管的字槽（CSAVE/步长表/实参暂存/块标记/VLA 维度等）
 * 无声明可挂，统一 9-tryte int 槽；char 填充用 TY_CHAR（SB 截 1 tryte）。type_basic 走驻留表。 */
static Type *slot_int_t(void){ static Type *t; if(!t) t=type_basic(CX.types,TY_INT); return t; }
static Type *slot_char_t(void){ static Type *t; if(!t) t=type_basic(CX.types,TY_CHAR); return t; }
static void load_mem(int dst,int base,int off,Type *ty){
    TypeKind k=type_kind(ty);
    chk_off(off);
    if(k==TY_BITINT){                                         /* C23 _BitInt(N)：读原始位型 → 有符号还原 */
        emit_ldst("LW", dst, off, base);
        if(ty->bit_signed) bitint_sign_extend(dst,ty->bit_width);
        return;
    }
    if(k==TY_BOOL)                                            /* _Bool：对象里只会是 0/1 */
        emit_ldst("LBU", dst, off, base);
    else if(k==TY_SCHAR || k==TY_TBOOL)                       /* LB：符号扩展（TY_TBOOL=有符号字节容器） */
        emit_ldst("LB", dst, off, base);
    else if(k==TY_CHAR || k==TY_UCHAR)                        /* 其余 char 零扩展（串层 char_signed 同口径） */
        emit_ldst("LBU", dst, off, base);
    else if(k==TY_TINT2)
        emit_ldst("LW4", dst, off, base);
    else
        emit_ldst("LW", dst, off, base);
}
static void store_mem(int src,int base,int off,Type *ty){
    TypeKind k=type_kind(ty);
    chk_off(off);
    if(k==TY_BITINT){                                         /* C23 _BitInt(N)：存原始位型。
        在临时寄存器里回绕——不改写调用方的寄存器（`int c = (b = 9);` 的表达式值
        仍须是 b 的数学值 −7，不是原始位型 9）。 */
        int save=CG.TDN; int r=tacq();
        emit_ri("ADDI", r, src, 0);
        bitint_to_raw(r,ty->bit_width);
        emit_ldst("SW", r, off, base);
        CG.TDN=save; return;
    }
    if(k==TY_BOOL){                                           /* _Bool：归一到 0/1 再存 */
        int save=CG.TDN; int r=tacq();
        emit_rr("SLTU", r, ZERO, src);
        emit_ldst("SB", r, off, base);
        CG.TDN=save; return;
    }
    if(k==TY_CHAR || k==TY_SCHAR || k==TY_UCHAR || k==TY_TBOOL)
        emit_ldst("SB", src, off, base);
    else if(k==TY_TINT2)
        emit_ldst("SW4", src, off, base);
    else
        emit_ldst("SW", src, off, base);
}
/* 0.1.16：任意栈帧偏移（自举 TU 帧 >1093 tryte）。小偏移一条 ADDI/LW；
 * 大偏移先用 SCRATCH 物化偏移再相加。地址寄存器不得与 SCRATCH 冲突。 */
static int off_small(int off){ return off >= -1093 && off <= 1093; }
static void addr_add_off(int dst, int base, int off) {
    if (off_small(off)) { emit_ri("ADDI", dst, base, off); return; }
    if (dst == base) {
        load_imm(SCRATCH, off);
        emit_rr("ADD", dst, base, SCRATCH);
    } else {
        load_imm(dst, off);
        emit_rr("ADD", dst, base, dst);
    }
}
static void load_off(int dst, int base, int off, Type *ty) {
    if (off_small(off)) { load_mem(dst, base, off, ty); return; }
    int adr = (dst == SCRATCH) ? 31 : SCRATCH;
    load_imm(adr, off);
    emit_rr("ADD", adr, base, adr);
    load_mem(dst, adr, 0, ty);
}
static void store_off(int src, int base, int off, Type *ty) {
    if (off_small(off)) { store_mem(src, base, off, ty); return; }
    int adr = (src == SCRATCH) ? 31 : SCRATCH;
    load_imm(adr, off);
    emit_rr("ADD", adr, base, adr);
    store_mem(src, adr, 0, ty);
}
static void load_glob(int dst,Global*g){
    /* 数据地址符号化（2026-11-22 §5.7）：烘焙常量在跨单元重排后错位（ecvt IN[40]
       实测踩烂库全局）；&name 在汇编期绑定到合并后的新槽 */
    emit_ri_sym("ADDI", SCRATCH, ZERO, g->name);
    if(!g->adt){ fprintf(stderr,"internal: global '%s' has no semantic type\n",g->name); exit(1); }   /* C2-e3b：导入不可解码串=诚实内部错误 */
    load_mem(dst,SCRATCH,0,g->adt);
}
static void store_glob(int src,Global*g){
    emit_ri_sym("ADDI", SCRATCH, ZERO, g->name);
    if(!g->adt){ fprintf(stderr,"internal: global '%s' has no semantic type\n",g->name); exit(1); }   /* C2-e3b */
    store_mem(src,SCRATCH,0,g->adt);
}
/* 地址表达式的深度：以带运行期维度的数组变量（VMT 形参 / VLA）为根逐层数——取下标剥一层（深度 +1），
 * 解引用等价于 [0]（深度 +1），取地址回到指针（深度 -1），指针 ± 整数、p++ 的值不改深度。
 * 深度 d 的数组操作数再取下标，步长取第 d 个运行期步长槽：int (*p)[2][n] 的 (*p)[i][j]
 * 与 p[0][i][j] 同深度。此前只认「变量」与「下标链」，解引用出来的数组按 9 tryte 步进
 * （(*p)[i][j] 读错行，c50272c 起即如此）。取不到返回 0。 */
static int vmt_index_depth(Node*l, LocVar**out, int*depth){
    Node *inner=NULL;
    if(!l) return 0;
    if(l->k==N_VAR){ LocVar*v=findloc(l->s);
        if(v&&(v->is_vmt||v->is_vla)){ *out=v; *depth=0; return 1; } return 0; }
    if(l->k==N_INDEX||l->k==N_DEREF) inner=(l->k==N_INDEX)?l->l:l->e;
    else if(l->k==N_ADDR&&l->e) inner=l->e;      /* &a[i]：回到指针，深度减一 */
    else if(l->k==N_BIN&&l->s&&(!strcmp(l->s,"+")||!strcmp(l->s,"-"))){
        Type *lt=expr_type_adt(l->l);             /* 指针 ± 整数：只看指针一侧 */
        inner=(lt&&(type_is_ptr_t(lt)||type_kind(lt)==TY_ARRAY))?l->l:l->r;
    }
    else if((l->k==N_POSTINC||l->k==N_PREINC)&&l->e) inner=l->e;
    if(!inner) return 0;
    {   LocVar*v=NULL; int d=0;
        if(vmt_index_depth(inner,&v,&d)){
            if(l->k==N_ADDR){ if(d<1) return 0; *out=v; *depth=d-1; return 1; }
            *out=v; *depth=(l->k==N_INDEX||l->k==N_DEREF)?d+1:d; return 1; }
    }
    return 0;
}
/* 深度为 depth 的数组操作数取下标用的运行期步长槽（VMT 形参查 stride_off 表，VLA 查维度槽）。
 * 这一层是静态大小则返回 -1：调用方按类型大小算。下标、sizeof、指针运算三处共用。 */
static int rt_stride_off(LocVar*v,int depth){
    if(!v||depth<0) return -1;
    if(v->is_vmt){ VmtVar*vi=vmt_var_of(v); return (vi&&depth<vi->ndims)?vi->stride_off[depth]:-1; }
    if(v->is_vla){ int levels=v->vla_ndims-1; return depth<levels?v->off+18+9*(depth+1):-1; }
    return -1;
}
/* 标量初始化项：拆掉包着标量的花括号（`(int){{7}}`、成员 `{3}`、`int x = {7}`）。
 * 空列表原样返回（调用方按 0 处理）。与声明路径"标量 {x}：取第一个元素"同口径。 */
static Node*scalar_init_item(Node*init){
    Node*first=init;
    while(first&&first->k==N_INITLIST&&first->lx->nitems>0) first=first->lx->items[0];
    return first;
}
/* 把"元素的起始地址"算进寄存器并返回 */
static int addr_of(Node*n){
    Node*lv = (n->k==N_ADDR)? n->e : n;
    if(lv->k==N_COMPOUND&&!struct_of(lv->cx?lv->cx->fty:NULL)&&!(lv->cx&&lv->cx->fty&&type_kind(lv->cx->fty)==TY_ARRAY)){   /* C2-b */
        /* &(T){v}（标量复合字面量的地址）：对象落帧内匿名缓冲——值语境不占缓冲
           （eval_r N_COMPOUND 直接走标量求值），只有取地址才真的物化 */
        int base=CG.SRET_BASE+(lv->cx?lv->cx->sret_off:-1);
        int d0=CG.TDN; int v=eval(lv);
        store_off(v,8,base,lv->cx?lv->cx->fty:NULL);
        CG.TDN=d0;
        { int a=tacq(); addr_add_off(a,8,base); return a; }
    }
    if(lv->k==N_VAR){
        LocVar*v=findloc(lv->s);
        if(!v){
            Global*g=global_find(lv->s);
            if(g){ int r=tacq(); emit_ri_sym("ADDI", r, ZERO, g->name); return r; }
            {   /* &func 取函数地址豁免；真未声明 → 报错（静默地址 0 = 零页写）。
                   地址走符号 ADDI（汇编期绑定，含导入函数）——烘焙常量会被
                   peephole 前移变陈旧（cmp_char 44 vs 40 实证） */
                if(is_known_fn(lv->s)){ int r=tacq(); emit_ri_sym("ADDI", r, ZERO, lv->s); return r; }
            }
            fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
            exit(2);
        }
        if(v->is_static){
            int r=tacq();
            emit_ri_sym("ADDI", r, ZERO, v->g->name);
            return r;
        }
        if(v->is_vla){ int r=tacq(); load_off(r,8,v->off,slot_int_t()); return r; }
        if(!v->spilled){
            fprintf(stderr,"UNSUPPORTED: address of register-allocated local '%s'\n",lv->s);
            exit(2);
        }
        { int r=tacq();
        /* &x：x 的栈槽地址。指针变量也一样——&p 要的是 p 自身的
         * 槽地址（char**），不是 p 的值（那是 *p / N_DEREF 的语义，
         * 在 eval N_DEREF 分支处理）。 */
        addr_add_off(r, 8, v->off);
        return r; }
    }
    if(lv->k==N_DEREF){ int a=eval(lv->e); return rwcopy(a); }   /* *p 的地址= p 的值，不能改写 p */
    if(lv->k==N_INDEX){
        Type *bt=expr_type_adt(lv->l);
        Type *et=bt?type_base(bt):NULL;
        int es=et?(int)type_size(et):9;
        if(es<=0) es=9;
        int base = (bt && type_kind(bt)==TY_ARRAY)? addr_of(lv->l)
                                                    : rwcopy(eval(lv->l));
        LocVar *vv=NULL; int vdepth=-1;
        vmt_index_depth(lv->l,&vv,&vdepth);
        int stride_off=rt_stride_off(vv,vdepth);
        int rt_stride = stride_off>=0;
        int dbase = CG.TDN;                        /* base 之后的水位 = 结果所在深度+1 */
        int idx  = eval(lv->r);
        if(rt_stride){
            int st=tacq();
            load_off(st, 8, stride_off, slot_int_t());
            if(in_tpool(idx)) emit_rr("MUL", idx, idx, st);
            else { int t=tacq(); emit_rr("MUL", t, idx, st); idx=t; }
        } else if(es!=1){
            load_imm(SCRATCH,es);
            if(in_tpool(idx)) emit_rr("MUL", idx, idx, SCRATCH);
            else {                              /* 索引直接来自变量寄存器，缩放要用临时 */
                int t=tacq();
                emit_rr("MUL", t, idx, SCRATCH);
                idx=t;
            }
        }
        emit_rr("ADD", base, base, idx);
        /* 按标记回退水位：索引是表达式才占过临时，是变量则根本没占，
           用 TDN-- 会把 base 一起释放掉，导致上层复用 base 的寄存器。 */
        CG.TDN=dbase;
        return base;
    }
    if(lv->k==N_MEMBER){
        Type *bt=expr_type_adt(lv->l);
        int base;
        if(lv->arrow){
            base=rwcopy(eval(lv->l));
            if(bt) bt=type_base(bt);
        }
        else base=addr_of(lv->l);
        int off=-1;
        TypeStruct *sd=type_struct_info(bt);
        if(sd){
            for(int i=0;i<sd->nfields;i++)
                if(sd->fields[i].name&&!strcmp(sd->fields[i].name,lv->s)){
                    off=(int)sd->fields[i].offset; break;
                }
        }                                   /* 成员表从 Type ADT 取（C1-2 起定义即登记） */
        if(off<0){
            char *sty=bt?type_to_string(bt):NULL; /* TRV-TY-EXEMPT: member-diag 未知成员诊断打印 C4 */
            fprintf(stderr,"UNSUPPORTED: unknown member '%s' (base '%s', base-expr kind=%d name=%s, arrow=%d, fn=%s)\n",
                    lv->s,sty?sty:"(null)",lv->l?lv->l->k:-1,(lv->l&&lv->l->s)?lv->l->s:"?",lv->arrow,CG.CURFN?CG.CURFN:"?");
            free(sty); exit(2);
        }
        if(off) addr_add_off(base,base,off);
        return base;
    }
    return eval(n);
}

static int eval(Node*n){
    if(++SYM.GDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"expression AST too deep on eval (>%d)\n",AST_DEPTH_MAX); exit(1); }
    /* M3-3c：表达式求值期间发射的记录带类型来源。按节点来源判（不按 n->ty 有无判）：
     * 合成节点= TEMP，源码节点= ADT。出 eval 即恢复——序言/尾声/_start/导入体仍是 NA。 */
    int ts0=CG.TSRC_CUR;
    CG.TSRC_CUR = (n&&n->synth)?TY_SRC_TEMP:TY_SRC_ADT;
    int r=eval_r(n);
    CG.TSRC_CUR=ts0;
    SYM.GDEPTH--;
    return r;
}
static int type_is_complex_t(Type*t){
    TypeStruct *sd=type_struct_info(t);
    return sd&&sd->tag&&!strcmp(sd->tag,"__trv_complex");
}
/* 复数加减：re/im 两个 9-tryte 字逐分量运算，结果写入 dst 地址。 */
static void complex_bin_into(int dst,Node*bin){
    int l=addr_of(bin->l), r=addr_of(bin->r);
    int save=CG.TDN;
    int sub=!strcmp(bin->s,"-");
    for(int off=0;off<18;off+=9){
        CG.TDN=save;
        int a=tacq(), b=tacq();
        load_mem(a,l,off,slot_int_t());
        load_mem(b,r,off,slot_int_t());
        emit_rr(sub?"SUB":"ADD", a, a, b);
        store_mem(a,dst,off,slot_int_t());
    }
    CG.TDN=save;
}
static LocVar *vmt_of(Node*n, int *depth){
    LocVar *v=NULL; int d=-1;
    if(vmt_index_depth(n,&v,&d)){ *depth=d; return v; }
    return NULL;
}
/* 自增自减的步长加法：dst = src + 步长。指针按所指对象的大小缩放（语义类型优先，取不到按布局串）；
 * 所指对象带运行期维度（指向数组的指针形参，p++ / --p）时步长在步长槽里，走 ADD / SUB——
 * 此前一律拼成立即数，p++ 走不满一行。d 只取 ±1。l 与 g 恰一非空（局部变量 / 全局量）。 */
static void inc_step_add(int dst,int src,LocVar *l,Global *g,int d){
    int so=(l&&l->is_vmt)?rt_stride_off(l,0):-1;
    if(so>=0){
        int st=tacq(); load_off(st,8,so,slot_int_t());
        emit_rr(d<0?"SUB":"ADD", dst, src, st);
        return;
    }
    long long es=0;
    Type *t=(l&&l->adt)?l->adt:(g?g->adt:NULL);
    if(t&&type_is_ptr_t(t)){ Type *et=type_base(t); if(et) es=type_size(et); }
    if(es<=0){ char *sty=l?l->ty:(g?g->ty:NULL);   /* 语义类型缺席（TRVO 导入等）退回布局串 */
        if(is_ptr(sty)){ char pb[160]; pointee(sty,pb,sizeof pb); es=ty_bytes(pb); } /* TRV-TY-EXEMPT: pointee-sentinel pointee 哨兵三连（B8 复核 Type* 空判定） C4 */
        else es=1; }
    emit_ri("ADDI", dst, src, d*es);
}
/* 间接调用的被调地址所在寄存器。解引用形态 (*fp)(…)：fp 指向函数时，函数指称的地址就是 fp 的值——
 * 那一层解引用不发射 load（类型未知也按这个旧口径）；fp 指向「函数指针」时（int (**pp)(int); (*pp)(…)，
 * 或 *(tab + i)）*fp 仍是指针，要多读一次——此前解析期把解引用丢掉，这类调用跳进数据。
 * 其余目标（变量 / 成员 / 下标 / 强转 / 调用结果）求值即得函数地址。 */
static int call_target_reg(Node *e){
    Type *t=expr_type_adt(e);
    if(e->k==N_DEREF&&!(t&&type_kind(t)==TY_PTR)) return eval(e->e);
    return eval(e);
}
/* 初始化式生成（gen_init_at）放临时寄存器的水位基线：语句级声明是 0；复合字面量在表达式里求值时是
 * 进入时的 TDN——外层表达式可能有活着的临时（`x * 2 + (struct P){7}.a` 应得 67，此前初始化式把水位
 * 归零、覆写外层的临时，实得 14）。eval_r N_COMPOUND 进入时置位、返回前复原。 */
static int eval_leaf(Node*n){
    switch(n->k){
    case N_NUM: {
        for(int i=0;i<CG.CC_N;i++) if(CG.CC_V[i]==n->numw) return CG.CC_R[i];  /* 已预装：只读共享 */
        int r=tacq(); load_imm128(r,n->numw); return r;
    }
    case N_STR: { int r=tacq(); char sb[64]; snprintf(sb,sizeof(sb),"__strocc_%d",n->strsym); emit_ri_sym("ADDI", r, ZERO, sb); return r; }
    case N_SIZEOF: {                                /* gen 期折叠：局部类型此刻已在 LOC 表
     * （TDN 不归零——组合表达式里归零会让后续求值复用本寄存器覆写 18，实证 88≠80） */
        int r=tacq();
        if(!n->s && n->e){
            Node*e=n->e; LocVar*v=NULL; int vdepth=-1;
            if(e->k==N_VAR){ v=findloc(e->s); if(v&&v->is_vla){ load_off(r,8,v->off+9,slot_int_t()); return r; } }
            else if(e->k==N_INDEX||e->k==N_DEREF){   /* 被取下标 / 被解引用的那一层：大小 = 该深度的步长槽 */
                vmt_index_depth(e->k==N_INDEX?e->l:e->e,&v,&vdepth);
                int so=rt_stride_off(v,vdepth);
                if(so>=0){ load_off(r,8,so,slot_int_t()); return r; }
            }
        }
        Type *sof=n->cx?n->cx->fty:NULL;   /* C2-c：类型形态走操作数语义类型（解析期随节点） */
        int sz = sof ? (int)type_size(sof)
             : (n->e&&n->e->k==N_STR) ? n->e->slen
             : (n->e ? (int)type_size(expr_type_adt(n->e)) : 9);
        load_imm(r, sz);
        return r;
    }
    case N_VAR: {
        LocVar*v=findloc(n->s);
        /* 局部 static：对象在全局区，名字仍按块作用域解析。 */
        if(v&&v->is_static){
            if((v->adt&&type_kind(v->adt)==TY_ARRAY)||struct_of(v->adt)) return addr_of(n);   /* C2-b */
            int r=tacq();
            load_glob(r,v->g);
            return r;
        }
        if(v&&v->is_vla) return addr_of(n);
        /* 全局优先级：局部遮蔽全局（C 作用域规则）。
         * 数组/结构体全局：值=地址；标量/指针全局：按类型 LW/LB。 */
        if(!v){
            Global*g=global_find(n->s);
            if(g){
                if((g->adt&&type_kind(g->adt)==TY_ARRAY)||struct_of(g->adt)) return addr_of(n);   /* C2-b */
                int r=tacq();
                load_glob(r,g);
                return r;
            }
            {   /* 函数名 -> 函数地址（函数指针语义，供 __libc_start_main(main) 等）。
                   地址走符号 ADDI（汇编期绑定，含导入函数）——烘焙常量会被
                   peephole 前移变陈旧（cmp_char 44 vs 40 实证） */
                if(is_known_fn(n->s)){ int r=tacq(); emit_ri_sym("ADDI", r, ZERO, n->s); return r; }
            }
        }
        /* 数组名求值 = 数组首地址（C 的退化规则）；结构体同理 —— 结构体右值的
         * "值"就是首地址，真正按值拷贝由赋值/传参/返回这些消费方自己做。 */
        if(v&&((v->adt&&type_kind(v->adt)==TY_ARRAY)||struct_of(v->adt))) return addr_of(n);   /* C2-b */
        /* 常驻寄存器里的变量直接返回其寄存器，省掉 `ADDI t, s, 0` 这次拷贝。
           结果因此是只读的，上级若要写必须先 dstof()。 */
        if(v&&!v->spilled&&v->reg>0) return v->reg;
        int r=tacq();
        if(!v){
            /* 诚实报错（2026-11-22，未声明标识符专项）：未知符号静默零页
               比编译失败危险得多（P4 实测 IN[k] 未声明 → 全 ±0 错码）。
               函数名豁免已在上方 fn_label_addr 分支完成；隐式声明函数的
               调用走 N_CALL 名字直发 + 链接期 scan_undef，不经此路径。 */
            fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",n->s);
            exit(2);
        }
        load_off(r,8,v->off,v->adt);                            /* 按类型选 LB/LBU/LW */
        return r;
    }
    case N_UN: {
        int a=eval(n->e);
        int d=dstof(a);                                  /* -x 不能原地改写 x */
        if(!strcmp(n->s,"-")){
            if(type_is_tint_t(expr_type_adt(n->e))){
                fprintf(stderr,"UNSUPPORTED: __tint has no unary '-' (Kleene system)\n");
                exit(2);
            }
            if(float_truth_ok(NULL,expr_type_adt(n->e),NULL) && !expr_has_cx_part(n)){
                d=emit_fneg_raw(a,CG.TDN);              /* B4-c: TF45 符号 trit 翻转 */
            } else {
                emit_rr("SUB", d, ZERO, a);
                bitint_canon_t(expr_type_adt(n->e),d);  /* C23：-x 的结果类型仍是 x 的位精度类型 */
            }
        }
        else if(!strcmp(n->s,"!")){
            if(float_truth_ok(NULL,expr_type_adt(n->e),NULL) && !expr_has_cx_part(n)){
                int tv=emit_ftruth(a,CG.TDN);
                d=tv; emit_ri("SLTIU", d, d, 1);        /* !a = !(a!=+0.0)，-0.0 也假 */
            } else emit_ri("SLTIU", d, a, 1);
        }
        else if(!strcmp(n->s,"~")){
            emit_rr1("TNOT", d, a);    /* 本征：2-t，~0=-1 */
            bitint_canon_t(expr_type_adt(n->e),d);
        }
        return d;
    }
    case N_DEREF: {
        Type *bt=expr_type_adt(n->e);
        Type *ty=bt?type_base(bt):NULL;
        /* 0.1.34 根修：struct/数组的“值”=首地址（与 N_VAR/N_MEMBER 同规则），
           *p 不得按标量 load_mem 读首字段——否则 `struct S b=*p;` 整块拷贝
           从首字段值当地址源，丢高偏移字段（RAII 同名用例挖出）。 */
        if(ty && (type_kind(ty)==TY_STRUCT || type_kind(ty)==TY_UNION
                  || type_kind(ty)==TY_ARRAY))
            return addr_of(n);
        int a=eval(n->e);
        int d=dstof(a);
        if(ty) load_mem(d,a,0,ty);
        else emit_ldst("LW", d, 0, a);
        return d;
    }
    case N_ADDR: return addr_of(n->e);
    case N_INDEX:
    case N_MEMBER: {
        Type *ty=expr_type_adt(n);
        int pa=addr_of(n);
        if(ty && (type_kind(ty)==TY_STRUCT || type_kind(ty)==TY_UNION))
            return pa;                            /* 成员本身是结构体：值是首地址 */
        if(ty && type_kind(ty)==TY_ARRAY) return pa; /* 数组成员退化为指针 */
        int d=dstof(pa);
        if(ty) load_mem(d,pa,0,ty);
        else emit_ldst("LW", d, 0, pa);
        return d;
    }
    default: break;
    }
    return -1;
}
/* U4-a：窄化 cast 的源求值——源是浮点标量时先经 FCVT.W.T 向零截断成全宽整数，
 * 再交回 eval_cast 的窄化分支做 REM/SLTU/bitint_canon/REMU；源是整数时原样返回。
 * 复数分量（__real__/__imag__ "类型视图 double、载荷整数"）排除，避免把整数载荷当 raw。 */
static int eval_narrow_src(Node*src,int d0){
    int v=eval(src);
    Type*ett=expr_type_adt(src);
    /* 窄化整数源（char/bool/tbool/tint2/bitint）本就是整数载荷，不做 f2i；
     * 复数分量是"类型视图 double、载荷整数"，同样排除（既有 ABI）。 */
    if(is_narrow_int_type(ett)||expr_has_cx_part(src)) return v;
    if(ett&&type_is_float_t(ett))
        return emit_fcvt_raw(v,0,d0);            /* f2i：向零截断 */
    return v;
}
static int eval_cast(Node*n,int d0){
    int ck_kind=-1;                           /* N_CAST 的目标语义种类（M3-3b B4-a：收窄判定按它） */
    switch(n->k){
    case N_CAST:
        { Type*ckt=expr_type_adt(n); ck_kind=ckt?type_kind(ckt):-1; }
        /* (type)cast：TriRV 标量全部 45-trit 等宽，cast 是类型标注。
         * 例外是窄化目标 —— musl 常用形态是
         * 指针 cast 与 (unsigned) 取模，指针 cast 无操作；
         * 1-tryte（char/__tbool）mod 243 归一（signed REM ≡ mod+sx5）；
         * __tint2（C2 方案 A）mod 3^20 + sx20（与 tri-gen/py 同口径）。 */
        if(ck_kind==TY_CHAR){
            int v=eval_narrow_src(n->e,d0);      /* U4-a：源浮点先 f2i 再窄化 */
            int d=dstof(v);
            if(d!=v) emit_ri("ADDI", d, v, 0);   /* 源必须是 d 本体（dstof 可能新配） */
            mod_floor_imm(d,243);                /* DEF-CAST-NARROW-CAST-NEG-01：负值也要落到 0..242 */
            return d;
        }
        if(ck_kind==TY_BOOL){
            /* (_Bool)v = v != 0（C 6.3.1.2）。DEF-F2BOOL-CAST-01：源是浮点时必须走
             * 真值转换（FEQ(a,+0.0)）——先 f2i 向零截断会把 0.5 / 1e-10 变成 0，
             * 而 -0.0 的 raw 非零，raw != 0 又会把它判真。 */
            Type*et=expr_type_adt(n->e);
            if(et&&type_is_float_t(et)&&!expr_has_cx_part(n->e)){
                int v=eval(n->e);
                return emit_ftruth(v,d0);
            }
            int v=eval_narrow_src(n->e,d0);      /* U4-a：窄化整数源原样归一 */
            return bool_canon_value(type_basic(CX.types,TY_BOOL),v);
        }
        if(ck_kind==TY_TBOOL){
            int v=eval_narrow_src(n->e,d0);      /* U4-a：源浮点先 f2i 再窄化 */
            int d=dstof(v);
            if(d!=v) emit_ri("ADDI", d, v, 0);
            mod_floor_imm(d,243);                /* 与 char 同一规则 */
            return d;
        }
        { int bw,bs; Type*cat=expr_type_adt(n);
          if(cat&&type_kind(cat)==TY_BITINT){ bw=cat->bit_width; bs=cat->bit_signed;   /* C2-f：语义版 */
              /* C23 cast 到 _BitInt(N)：化成规范值（原始位型 → 有符号还原）。
                 `(_BitInt(4))9` 的值是 −7，不是 9。 */
              int v=eval_narrow_src(n->e,d0);    /* U4-a：源浮点先 f2i 再位宽归一 */
              int d=dstof(v);
              if(d!=v) emit_ri("ADDI", d, v, 0);
              bitint_canon(d,bw,bs);
              return d;
          } }
        if(ck_kind==TY_TINT2){
            /* 常数装载不得用 SCRATCH（多段自覆写，见 load_imm128 守卫）——
               双临时 f/g 承载 3^20 与半阈值。 */
            int v=eval_narrow_src(n->e,d0);      /* U4-a：源浮点先 f2i 再窄化 */
            int f=tacq();
            int g=tacq();
            int d=dstof(v);
            load_imm(f,3486784401LL);       /* 3^20 */
            emit_rr("REMU", d, v, f);
            load_imm(g,1743392201LL);       /* 半阈值+1 */
            emit_rr("SLTU", f, d, g);
            emit_ri("SLTIU", f, f, 1);   /* d>=half → 负标志 */
            load_imm(g,3486784401LL);       /* g 复用：重装 3^20 */
            emit_rr("MUL", f, f, g);
            emit_rr("SUB", d, d, f);
            CG.TDN=d0+1;                       /* 回收 f/g 槽，d 保留为结果 */
            return d;
        }
        /* U3：标量整浮强转接 FCVT。源/目标类型由 expr_type_adt 给出：
         * 目标浮点 ← 源整数 → i2f；目标整数 ← 源浮点 → f2i（向零截断）。
         * 复数分量子树排除（__real__/__imag__ 是"类型视图 double、载荷整数"既有 ABI）。 */
        {
            int v=eval(n->e);
            int kind=conv_classify(expr_type_adt(n->e),expr_type_adt(n));
            if(kind==CONV_I2F) return emit_fcvt_raw(v,1,d0);   /* i2f：目标浮点 ← 源整数 */
            if(kind==CONV_F2I && !expr_has_cx_part(n)) return emit_fcvt_raw(v,0,d0); /* f2i */
            return v;
        }
    default: break;
    }
    return -1;
}
static int eval_compound(Node*n,int d0){
    switch(n->k){
    case N_COMPOUND: {
        /* 复合字面量：成员初始化写入帧内匿名缓冲，表达式值=缓冲首地址
         * （struct 表达式求值=首地址语义，与 sret 返回一致） */
        StructDef*sd=struct_of(expr_type_adt(n));
        int base=CG.SRET_BASE+(n->cx?n->cx->sret_off:-1);   /* 未经 sret_slot_walk 时按 -1 */
        if(!sd&&!(expr_type_adt(n)&&type_kind(expr_type_adt(n))==TY_ARRAY)){   /* C2-b：语义 kind */
            /* 标量复合字面量 (int){5}：直接走标量求值路径——值 = 初始化式经 (T) 转换，
               与 (T)v 同一条路，不占帧内缓冲（缓冲只给取地址，见 addr_of）。
               此前落到下面的数组缓冲路径：gen_init_at ↔ gen_init_list_node 对
               「标量类型 + 列表」互递归到栈溢出（rc=139）。 */
            Node*it=n->e?scalar_init_item(n->e):NULL;
            if(!it||it->k==N_INITLIST){                   /* (int){}：值为 0 */
                int z=tacq(); emit_ri("ADDI", z, ZERO, 0); return z;
            }
            /* 目标语义类型随复合字面量带上（DEF-CL-NARROW-01，2026-12-10）：这个临时强转节点此前只有类型串，
               下游按语义种类做的收窄（char / _Bool / __tbool / __tint2 / _BitInt）在它身上取不到类型而落空 */
            Node cv; memset(&cv,0,sizeof cv); cv.k=N_CAST; cv.s=n->s; cv.e=it; cv.ty=expr_type_adt(n);
            return eval(&cv);
        }
        if(!sd){
            /* 数组复合字面量 (int[3]){…}（2026-12-05；此前报"不是 struct"）。
               缓冲先整体清零——C11 6.5.2.5：未列出的成员/元素为 0，
               帧内缓冲是复用的，不清会读到上一轮调用的残留。 */
            int csz=(int)type_size(expr_type_adt(n));   /* C2-c */
            if(csz<=0||!n->e||(n->e->k!=N_INITLIST&&n->e->k!=N_STR)){
                fprintf(stderr,"UNSUPPORTED: 复合字面量类型 '%s' 不完整或初始化式非列表\n",n->s); exit(2);
            }
            int tb=CG.INIT_TDN_BASE; CG.INIT_TDN_BASE=d0;
            for(int zb=0; zb<csz; zb++) store_off(0, 8, base+zb, slot_char_t());
            int sub=0;
            gen_init_at(expr_type_adt(n), base, n->e, &sub);   /* C2-e1 */
            CG.TDN=d0;
            int ra=tacq();
            addr_add_off(ra, 8, base);
            CG.INIT_TDN_BASE=tb;
            return ra;
        }
        /* 初始化列表走与声明同一条路（部分花括号 / 扁平续填 / 字符串 / 嵌套聚合体值）。
           缓冲先整体清零：未列出的成员为 0（C11 6.5.2.5），帧内缓冲是复用的。 */
        if(!n->e||n->e->k!=N_INITLIST){
            fprintf(stderr,"UNSUPPORTED: 复合字面量类型 '%s' 的初始化式非列表\n",n->s); exit(2);
        }
        int tb=CG.INIT_TDN_BASE; CG.INIT_TDN_BASE=d0;
        {   int csz=(int)type_size(expr_type_adt(n)), zb;   /* C2-c */
            for(zb=0; zb<csz; zb++) store_off(0, 8, base+zb, slot_char_t()); }
        {   int sub=0; gen_init_at(expr_type_adt(n), base, n->e, &sub); }   /* C2-e1 */
        CG.TDN=d0;
        int r=tacq();
        addr_add_off(r, 8, base);
        CG.INIT_TDN_BASE=tb;
        return r;
    }
    default: break;
    }
    return -1;
}
static int eval_bin(Node*n,int d0){
    switch(n->k){
    case N_BIN: {
        const char*op=n->s;
        if(!strcmp(op,",")){                            /* 逗号表达式：左操作数求值后丢弃，值与类型取右操作数 */
            eval(n->l); CG.TDN=d0;
            int r=eval(n->r);
            if(r!=CG.TPOOL[d0]){ emit_ri("ADDI", CG.TPOOL[d0], r, 0); r=CG.TPOOL[d0]; }
            CG.TDN=d0+1; return r;
        }
        if(!strcmp(op,"&&")||!strcmp(op,"||")){          /* C 短路语义 */
            /* B4-c: -0.0 已可构造，浮点侧走 emit_ftruth 的 FEQ(a,+0.0)。
             * B4-e：按每侧自己的类型取真值——此前只有「两侧都是浮点」才走 FEQ，
             * 混合形态被 fsem 整体拒；放行后若仍按整侧口径会把 -0.0 判真。
             * 整数 / 指针 / 数组侧仍 SLTU(x != 0)。 */
            int ltf=float_truth_ok(NULL,expr_type_adt(n->l),NULL)
                  && !expr_has_cx_part(n->l);
            int rtf=float_truth_ok(NULL,expr_type_adt(n->r),NULL)
                  && !expr_has_cx_part(n->r);
            int a=eval(n->l);
            int d=dstof(a);
            if(ltf){
                int lv=emit_ftruth(a,CG.TDN);
                if(lv!=d) emit_ri("ADDI", d, lv, 0);
            } else emit_rr("SLTU", d, ZERO, a);   /* 整数/指针：bool(x) = (x != 0) */
            char*shortl=newlbl("short"),*endl=newlbl("logic");
            emit_branch(!strcmp(op,"&&")?"BEQ":"BNE", d, ZERO, shortl);
            int b=eval(n->r);
            int bd=dstof(b);
            if(rtf){
                int rv=emit_ftruth(b,CG.TDN);
                if(rv!=bd) emit_ri("ADDI", bd, rv, 0);
            } else emit_rr("SLTU", bd, ZERO, b);
            if(bd!=d) emit_ri("ADDI", d, bd, 0);
            emit_jal(ZERO, endl);
            lbl(shortl);
            emit_ri("ADDI", d, ZERO, !strcmp(op,"&&")?0:1);
            lbl(endl);
            CG.TDN=d0+1;
            return d;
        }
        /* 常量乘法强度削减：小常量展开成加法链，避开 70ns 的硬件乘法。
         * U1-0：浮点操作数不得走整数加法链——nm->numw 是 45-trit 位模式，
         * 把 TF45 raw 当整数常量展开即静默错编；先按 expr_type_adt 判类型，
         * 浮点一律落到下方通用数值路径（U2 才在该路径接 F 算术发射）。 */
        if(!strcmp(op,"*")&&(n->l->k==N_NUM||n->r->k==N_NUM)){
            Node*nm=n->r->k==N_NUM?n->r:n->l;
            Node*vr=n->r->k==N_NUM?n->l:n->r;
            long long c=(long long)nm->numw;
            if(num_fits_ll(nm)&&!type_is_float_t(expr_type_adt(nm))&&!type_is_float_t(expr_type_adt(vr))&&c!=0&&c!=1&&c!=-1&&vr->k!=N_NUM&&mul_chain_cost(c)<=12){
                int a=eval(vr);
                int d=tacq();                          /* 必须与 a 分开：a 的原值还要用 */
                mul_const_into(d,a,c<0?-c:c);
                if(c<0) emit_rr("SUB", d, ZERO, d);
                if(d!=CG.TPOOL[d0]){ emit_ri("ADDI", CG.TPOOL[d0], d, 0); d=CG.TPOOL[d0]; }
                CG.TDN=d0+1;
                return d;
            }
        }
        Type *lt=expr_type_adt(n->l), *rt=expr_type_adt(n->r);
        if(type_is_complex_t(lt)||type_is_complex_t(rt)){
            /* P5 _Complex：逐分量加减只在三处拦截——`c = a ± b`（N_ASSIGN）、
               `c ±= …`、sret 函数 `return a ± b`。落到这里的复数 Bin（声明初始化式
               `s = a + b`、实参、__real__ (a+b)…）此前走通用数值路径：两个"值=首地址"
               的操作数被 ADD 成一个悬空地址再整块拷贝——静默错编（2026-12-05 探针
               实测 0,0）。诚实拒绝。 */
            fprintf(stderr,"UNSUPPORTED: _Complex 表达式仅支持 `c = a ± b`、`c ±= …`、`return a ± b`（其余上下文子集外）\n");
            exit(2);
        }
        {   /* __tint/__tbool Kleene 门控（批B，2026-11-23）：与 tri-tcc C1 同口径。
               允许 & |（本征直发即 TAND/TOR）与 ==/!=（位型全等）；拒绝
               ^ < > <= >= + - * / % << >>；混 int 报错（==0/!=0 常量豁免）。
               && || 走 int 真值路径（与 tri-tcc 同，不入契约）。 */
            int ltint=type_is_tint_t(lt), rtint=type_is_tint_t(rt);
            if(ltint&&rtint){
                if(strcmp(op,"&")&&strcmp(op,"|")&&strcmp(op,"==")&&strcmp(op,"!=")){
                    fprintf(stderr,"UNSUPPORTED: __tint has no '%s' (Kleene system: no xor/order/arithmetic)\n",op);
                    exit(2);
                }
            } else if(ltint!=rtint){
                int zero_side = (n->l->k==N_NUM && n->l->numw==0)
                             || (n->r->k==N_NUM && n->r->numw==0);
                if(!((!strcmp(op,"==")||!strcmp(op,"!=")) && zero_side)){
                    fprintf(stderr,"UNSUPPORTED: implicit mixing of int and __tint/__tbool is not allowed\n");
                    exit(2);
                }
            }
        }
        int a=eval(n->l);
        int b=eval(n->r);
        /* U2/U3：浮点四则接 B3 F 后端。a/b 是 TF45 raw 所在的整数寄存器；
         * 经 gen_func 预留的专用槽 FLW 进 freg（虚拟号 64..95），由
         * FADD/FSUB/FMUL/FDIV 精确算术，再 FSW 回槽、LW 回 TPOOL[d0]——
         * 维持"结果落在窗口基址"的求值不变量。freg 虚拟号绝不进 TPOOL。
         * U3：混合类型（一侧 int）时整数侧先 FCVT.F 成 TF45 raw 再入 F 算术；
         * 比较 / 真值仍由 fsem 拦住（U4）。 */
        {
            int lf=type_is_float_t(lt), rf=type_is_float_t(rt);
            int same_f=lf&&rf, mixed=(lf!=rf);
            if((same_f||mixed) && is_float_arith_op(op) && !expr_has_cx_part(n)){
                if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F arithmetic without raw-move slot\n"); exit(2); }
                int ra=a, rb=b;
                /* 整数侧 → TF45 raw，落到独立槽（避免覆盖另一操作数） */
                if(mixed && !lf) ra=emit_fcvt_raw(a,1,d0+2);
                else if(mixed && !rf) rb=emit_fcvt_raw(b,1,d0+2);
                int fa=facq(), fb=facq();
                if(fa<0||fb<0){
                    fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F arithmetic > %d)\n",TRV_FVAL_CAP);
                    exit(2);
                }
                int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*9;
                store_off(ra, 8, so, slot_int_t());
                if(emit_flw_v("FLW", fa, 8, so)!=0){ fprintf(stderr,"internal: FLW lhs failed\n"); exit(2); }
                store_off(rb, 8, so, slot_int_t());
                if(emit_flw_v("FLW", fb, 8, so)!=0){ fprintf(stderr,"internal: FLW rhs failed\n"); exit(2); }
                const char*fop=!strcmp(op,"+")?"FADD":!strcmp(op,"-")?"FSUB":!strcmp(op,"*")?"FMUL":"FDIV";
                if(emit_farith_v(fop, fa, fa, fb)!=0){ fprintf(stderr,"internal: F arithmetic emit failed\n"); exit(2); }
                if(emit_fsw_v("FSW", fa, 8, so)!=0){ fprintf(stderr,"internal: FSW result failed\n"); exit(2); }
                int d=CG.TPOOL[d0];
                load_off(d, 8, so, slot_int_t());
                frel(); frel();
                CG.TDN=d0+1;
                return d;
            }
        }
        /* B4-a: 浮点关系比较接 F 发射（值上下文）。两侧 raw 经 FLW 借入 freg，
         * emit_fcmp_v 把 0/1 落整数寄存器 CG.TPOOL[d0]（不求 FSW/LW，结果本就是
         * 整数）。映射注意：FEQ/FLT/FLE 都是「fs1 op fs2」——
         *   < → FLT(a,b)；> → FLT(b,a) 交换；<= → FLE(a,b) 不交换；
         *   >= → FLE(b,a) 交换；== → FEQ(a,b)；!= → FEQ(a,b)+SLTIU 取反。
         * 前置方案 §2.1 曾把 <=/>= 的交换写反，此处以语义为准（锁用不对称值钉死）。
         * 混合类型（一侧整数）先把整数侧 FCVT.F 成 raw，与 U3 算术同构。 */
        if(is_float_cmp_op(op) && !expr_has_cx_part(n)
           && (type_is_float_t(lt)||type_is_float_t(rt))){
            if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F comparison without raw-move slot\n"); exit(2); }
            int ra=a, rb=b;
            if(!type_is_float_t(lt)&&type_is_float_t(rt)) ra=emit_fcvt_raw(a,1,d0+2);
            else if(type_is_float_t(lt)&&!type_is_float_t(rt)) rb=emit_fcvt_raw(b,1,d0+2);
            int fa=facq(), fb=facq();
            if(fa<0||fb<0){
                fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F comparison > %d)\n",TRV_FVAL_CAP);
                exit(2);
            }
            int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*9;
            store_off(ra, 8, so, slot_int_t());
            if(emit_flw_v("FLW", fa, 8, so)!=0){ fprintf(stderr,"internal: FLW cmp lhs failed\n"); exit(2); }
            store_off(rb, 8, so, slot_int_t());
            if(emit_flw_v("FLW", fb, 8, so)!=0){ fprintf(stderr,"internal: FLW cmp rhs failed\n"); exit(2); }
            const char*fop; int swap=0, negate=0;
            if(!strcmp(op,"<"))       { fop="FLT"; }
            else if(!strcmp(op,">"))  { fop="FLT"; swap=1; }
            else if(!strcmp(op,"<=")) { fop="FLE"; }
            else if(!strcmp(op,">=")) { fop="FLE"; swap=1; }
            else if(!strcmp(op,"==")) { fop="FEQ"; }
            else                      { fop="FEQ"; negate=1; }   /* != */
            int d=CG.TPOOL[d0];
            if(emit_fcmp_v(fop, d, swap?fb:fa, swap?fa:fb)!=0){ fprintf(stderr,"internal: F compare emit failed\n"); exit(2); }
            if(negate) emit_ri("SLTIU", d, d, 1);
            frel(); frel();
            CG.TDN=d0+1;
            return d;
        }
        /* 目标寄存器优先复用本次表达式的私有临时；两侧都是常驻寄存器
           （`a * b` 这种纯变量运算）时才新取一个。 */
        int d = in_tpool(a)? a : (in_tpool(b)? b : tacq());
        if(d!=CG.TPOOL[d0]){                    /* 维持"结果落在 TPOOL[d0]"的不变量 */
            emit_ri("ADDI", CG.TPOOL[d0], d, 0);
            d=CG.TPOOL[d0];
        }
        if(!strcmp(op,"<<")||!strcmp(op,">>")){
            /* 三值本征移位（2026-11-22 方言拍板）：<< = ×3^k（SLLI），>> =
               ÷3^k 向零截断（SRAI，≡ 除法）或 raw ÷3^k（SRLI，无符号）。
               有符号性只看**左操作数**：移位量的符号性无关紧要，
               而 char/uchar 提升成 int 后必然非负，按有符号处理结果一致。 */
            int uns = type_is_uint_t(lt);
            int isl = op[0]=='<';
            long long k;
            if(node_const_int(n->r,&k)){
                if(k<0){ fprintf(stderr,"UNSUPPORTED: 移位量为负 %lld（C 语义未定义）\n",k); exit(2); }
                if(k>4096){ fprintf(stderr,"UNSUPPORTED: 移位量 %lld 过大\n",k); exit(2); }
                if(isl) emit_shl_k(d,a,k); else emit_shr_k(d,a,k,uns);
            } else {
                /* 变量移位：单条原生指令（移位量硬件取 mod 3^7） */
                if(isl) emit_rr("SLL", d, a, b);
                else emit_rr(uns?"SRL":"SRA", d, a, b);
            }
            bitint_canon_t(lt,d);                        /* 移位结果类型 = 左操作数的位精度类型 */
            CG.TDN=d0+1;
            return d;
        }
        /* 数组退化为指针（2026-12-04 根修）：`a + 1` `2 + a` `p - a` `&a[3] - a`
         * 里数组型操作数必须按"指向首元素的指针"参与 ± 与指针差。此前只认
         * TY_PTR，数组操作数落到通用 ADD——偏移不乘元素尺寸（`int a[4];
         * *(a+1)` 读 a+1 而不是 a+9），指针差把数组当地址整数再乘回去。
         * 自编译源码不走这条路径，自举固定点与既有套件都没暴露（探针 15/22 错）。 */
        int lptr=type_is_ptr_t(lt)||(lt&&type_kind(lt)==TY_ARRAY);
        int rptr=type_is_ptr_t(rt)||(rt&&type_kind(rt)==TY_ARRAY);
        int ldepth=-1, rdepth=-1;
        LocVar *lvmt=lptr?vmt_of(n->l,&ldepth):NULL;
        LocVar *rvmt=rptr?vmt_of(n->r,&rdepth):NULL;
        if((!strcmp(op,"+")||!strcmp(op,"-"))&&lptr&&!rptr){
            int so=rt_stride_off(lvmt,ldepth), st=-1;   /* 运行期步长：VMT 形参与 VLA，含解引用出来的数组 */
            if(so>=0){ st=tacq(); load_off(st,8,so,slot_int_t()); }
            Type *et=type_base(lt);
            int es=et?(int)type_size(et):9; if(es<=0) es=9;
            if((st>=0||es!=1)&&!in_tpool(b)){
                /* 缩放结果不得落在基址寄存器上：d 优先取 a 的临时槽（数组地址
                   `a + i` 里 a 是 ADDI 出来的临时，d==a 是常态），原地 MUL 会
                   冲掉基址，随后 ADD d,a,d 变成偏移自加（*(a+i) 读错，2026-12-04）。 */
                int t=(d==a)?tacq():d;
                if(st>=0) emit_rr("MUL", t, b, st);
                else { load_imm(SCRATCH,es);
                       emit_rr("MUL", t, b, SCRATCH); }
                emit_rr(op[0]=='+'?"ADD":"SUB", d, a, t);
                CG.TDN=d0+1; return d;
            }
            if(st>=0) emit_rr("MUL", b, b, st);
            else if(es!=1){ load_imm(SCRATCH,es); emit_rr("MUL", b, b, SCRATCH); }
        } else if(!strcmp(op,"+")&&rptr&&!lptr){
            int so=rt_stride_off(rvmt,rdepth), st=-1;
            if(so>=0){ st=tacq(); load_off(st,8,so,slot_int_t()); }
            Type *et=type_base(rt);
            int es=et?(int)type_size(et):9; if(es<=0) es=9;
            if((st>=0||es!=1)&&!in_tpool(a)){
                int t=(d==b)?tacq():d;             /* 同上：乘积不得冲掉基址 b */
                if(st>=0) emit_rr("MUL", t, a, st);
                else { load_imm(SCRATCH,es);
                       emit_rr("MUL", t, a, SCRATCH); }
                emit_rr("ADD", d, t, b);
                CG.TDN=d0+1; return d;
            }
            if(st>=0) emit_rr("MUL", a, a, st);
            else if(es!=1){ load_imm(SCRATCH,es); emit_rr("MUL", a, a, SCRATCH); }
        } else if(!strcmp(op,"-")&&lptr&&rptr){
            emit_rr("SUB", d, a, b);
            int so=rt_stride_off(lvmt,ldepth);
            if(so>=0){ int st=tacq(); load_off(st,8,so,slot_int_t());
                      emit_rr("DIV", d, d, st); }
            else { Type *et=type_base(lt); int es=et?(int)type_size(et):9; if(es<=0) es=9;
                   if(es!=1){ load_imm(SCRATCH,es); emit_rr("DIV", d, d, SCRATCH); } }
            CG.TDN=d0+1;
            return d;
        }
        if(!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")){
            /* 三值本征：TAND(min)/TOR(max)/XOR(mod-3 加)，单条直发 */
            emit_rr(op[0]=='&'?"TAND":op[0]=='|'?"TOR":"XOR", d, a, b);
            { Type*brt=bitint_result_t(lt,rt); if(brt) bitint_canon_t(brt,d); }
            CG.TDN=d0+1;
            return d;
        }
        int uns = type_is_uint_t(lt)||type_is_uint_t(rt);
        const char*ins=binop_insn(op);
        int arith=strcmp(op,"<")&&strcmp(op,"<=")&&strcmp(op,">")&&strcmp(op,">=")
                 &&strcmp(op,"==")&&strcmp(op,"!=");
        Type*brt=arith?bitint_result_t(lt,rt):NULL;      /* 比较结果是 int 0/1，不回绕 */
        if(ins){
            if(uns&&!strcmp(ins,"DIV")) ins="DIVU";
            else if(uns&&!strcmp(ins,"REM")) ins="REMU";
            emit_rr(ins, d, a, b);
        }
        else emit_rel_u(op,d,a,b,uns);
        if(brt) bitint_canon_t(brt,d);                   /* 两个位精度操作数：结果回绕到结果类型 */
        CG.TDN=d0+1;                                        /* 释放右操作数 */
        return d;
    }
    default: break;
    }
    return -1;
}
/* B4-d：浮点标量 ++/-- 的公共体。整数路径 inc_step_add 的步长是 ADDI 1，对 TF45 raw 是错编
 * （raw(1.0)=492382671561522338679，不是 1）——改走 emit_fincdec（FADD/FSUB ±1.0，借 freg 搬 raw）。
 * 按存储方式各读一次、写一次：局部变量（常驻寄存器 / 帧槽）、全局与函数内 static、经地址访问的
 * 左值（*p / v[i] / s.m——地址只求一次，与复合赋值同一个 C 法：E1 只求值一次）。
 * postfix=1 时结果取旧值，否则取新值；结果落 TPOOL[进入时的基址]，TDN 回到基址 +1——返回值仍占着
 * 池位，不能清零（清零后同一表达式里的后续临时会复用这个寄存器，把结果冲掉）。
 * 左值不是浮点标量（或是复数分量：视图 double、载荷整数）时返回 0，调用方走整数路径。 */
static int float_incdec(Node*lv,int dec,int postfix,int*res){
    Type*ft=expr_type_adt(lv);
    if(!(ft&&type_is_float_t(ft)&&!expr_has_cx_part(lv))) return 0;
    int base=CG.TDN, pa=0; Global*gg=NULL; LocVar*l=NULL;
    if(lv->k==N_VAR){
        l=findloc(lv->s);
        if(l&&l->is_static) gg=l->g;               /* 函数内 static：存储在全局区 */
        else if(!l){
            gg=global_find(lv->s);
            if(!gg){
                fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                exit(2);
            }
        }
    } else pa=(lv->k==N_MEMBER||lv->k==N_INDEX||lv->k==N_DEREF)?addr_of(lv):eval(lv);
    int oldv=tacq(), d0=CG.TDN;
    if(pa) load_mem(oldv,pa,0,ft);
    else if(gg) load_glob(oldv,gg);
    else if(l->spilled) load_off(oldv,8,l->off,l->adt);
    else emit_ri("ADDI", oldv, l->reg, 0);
    int nv=emit_fincdec(oldv,d0,dec);
    if(pa) store_mem(nv,pa,0,ft);
    else if(gg) store_glob(nv,gg);
    else if(l->spilled) store_off(nv,8,l->off,l->adt);
    else if(l->reg!=nv) emit_ri("ADDI",l->reg,nv,0);
    int rv=postfix?oldv:nv;                        /* 后缀：旧值；前缀：新值 */
    int r0=CG.TPOOL[base];
    if(rv!=r0) emit_ri("ADDI", r0, rv, 0);         /* 经地址访问时基址被地址临时占着，写回后它就没用了 */
    CG.TDN=base+1;
    *res=r0;
    return 1;
}
static int eval_store(Node*n){
    switch(n->k){
    case N_ASSIGN: {
        Node*lv=n->l;
        require_lvalue(lv,(int)n->numw);
        Type *lvty=expr_type_adt(lv);
        /* 复合赋值 × 非平凡左值：地址只求一次（C 法：E1 仅求值一次）。
         * 复合赋值在解析期展开成 N_ASSIGN{l=lv, s=op, r=Bin(op, lv, r)}——r 与 l
         * 共享同一 lv 节点；通用路径 eval(n->r) 与存储路径各走一遍 lv，
         * `*getp() += 5`、`p[i++] += 1` 的地址副作用执行两次（tri-tcc/宿主一次；
         * 2026-12-05 L6 变异模糊挖出）。修法：地址求一次 → 存进 collect_decls 为
         * 本语句站点分配的帧槽（右值可含调用，t/a 寄存器会被踩，只能落帧）→
         * 两侧左值换成 *槽，再走通用路径（读旧值、存回都经槽，无副作用）。
         * 地址不能留在临时池寄存器里跨 eval(b2)：求值契约要求 Bin 的结果落在
         * 窗口基址 TPOOL[d0]，池内但不在窗口基址的操作数会被当目标覆写。 */
        if(n->r&&n->r->k==N_BIN&&n->r->l==lv&&lv->k!=N_VAR&&lvty){
            if(n->strsym<1||n->strsym>CG.NLOC){
                fprintf(stderr,"internal: compound-assignment site '%s=' not pre-registered\n",n->r->s);
                exit(2);
            }
            CG.LOC[n->strsym-1].adt=type_ptr(CX.types,lvty,0);   /* type_base(槽类型)===lvty */
            int d0=CG.TDN;
            int pa=addr_of(lv);                       /* 地址恰一次 */
            LocVar*h=&CG.LOC[n->strsym-1];               /* addr_of 后按 下标重取（LOC 可能已扩容） */
            store_off(pa,8,h->off,h->adt);
            CG.TDN=d0;                                   /* 释放地址临时 */
            Node*un=nnew(N_VAR); un->s=h->name; un->synth=1;
            Node*dr=nnew(N_DEREF); dr->e=un; dr->synth=1;
            Node*b2=nnew(N_BIN); b2->s=n->r->s; b2->l=dr; b2->r=n->r->r; b2->synth=1;
            n->r=b2; n->l=dr; lv=dr;
        }
        if(type_is_complex_t(lvty) && n->r && n->r->k==N_BIN
           && (!strcmp(n->r->s,"+")||!strcmp(n->r->s,"-"))
           && type_is_complex_t(expr_type_adt(n->r->l))
           && type_is_complex_t(expr_type_adt(n->r->r))){
            int dst=addr_of(lv);
            complex_bin_into(dst,n->r);
            int res=tacq(); emit_ri("ADDI", res, dst, 0);
            return res;
        }
        if(type_is_rec_t(lvty)){                         /* 结构体/联合体整块拷贝 */
            int dst=addr_of(lv);
            int src=addr_of(n->r);
            int sz=(int)type_size(lvty); if(sz<0) sz=0;
            for(int o=0;o<sz;o+=9){
                emit_ldst("LW", SCRATCH, o, src);
                emit_ldst("SW", SCRATCH, o, dst);
            }
            int r=tacq();
            if(dst!=r) emit_ri("ADDI", r, dst, 0);
            return r;
        }
        /* —— 目标驱动求值：把右侧直接算进左值自己的常驻寄存器 ——
           只处理最常见且无副作用的形态（常量 / x op y / 另一个变量），
           其余仍走通用路径，行为完全不变。 */
        if(lv->k==N_VAR&&n->r){
            LocVar*tg=findloc(lv->s);
            Node*rhs=n->r;
            if(tg&&!tg->spilled&&tg->reg>0&&!type_is_ptr_t(lvty)){
                /* B4-d：下面三条整数捷径（x ± 小常量 → ADDI / x * 小常量 → 加法链 / x = x ± y）只对
                 * 「左值与右操作数都不是浮点标量」成立——浮点必须走通用路径的 eval_bin F 算术。
                 * 左值是浮点：a+=b 展开成 a=a+b，命中 ADDI 会拿整数加 raw（实测 a=-3+=2 得 0）；
                 * 右操作数是浮点：i=i+a 命中 x=x±y，做成整数加 raw（HEAD 5da4258 实测 i=5 得 4+raw(1.0)；
                 * 小指数字面量的 raw 是个小整数，i=i+1e-10 同样中招）。复合赋值放行后 i+=1.5 也走这里。 */
                int fast_int_ok = !(lvty&&type_is_float_t(lvty)&&!expr_has_cx_part(lv))
                    && !(rhs->k==N_BIN&&rhs->r&&!expr_has_cx_part(rhs->r)
                        &&type_is_float_t(expr_type_adt(rhs->r)));
                if(rhs->k==N_NUM){
                    /* U3：浮点字面量（FLT_MARK）赋给整数变量须经 FCVT.W.T，不能
                     * 把 TF45 raw 当普通整数装进变量（否则 int a=1.0 得到 raw 低位）。
                     * B4-0：反向——整数字面量/字符常量（a='c'）赋给浮点变量须经 FCVT.F
                     * 转 TF45 raw，否则把整数当 raw 存，VM 解读出错（实测 a='c' 得 0）。 */
                    Type*rt=expr_type_adt(rhs);
                    int rf=rt?type_is_float_t(rt):0;
                    int lf=type_is_float_t(lvty);
                    if(rt&&rf!=lf && !type_is_complex_t(lvty) && !expr_has_cx_part(lv)){
                        int d0=CG.TDN;
                        int tmp=tacq();
                        load_imm128(tmp,rhs->numw);
                        int cv=emit_fcvt_raw(tmp,lf?1:0,d0);   /* f2i 或 i2f */
                        if(cv!=tg->reg) emit_ri("ADDI", tg->reg, cv, 0);
                        CG.TDN=0;
                        return tg->reg;
                    }
                    load_imm128(tg->reg,rhs->numw); return tg->reg;
                }
                /* x = x ± 小常量 -> 一条 ADDI（浮点让路，见 fast_int_ok） */
                if(fast_int_ok
                   && rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&!strcmp(rhs->l->s,lv->s)&&
                   rhs->r&&rhs->r->k==N_NUM&&num_fits_ll(rhs->r)&&(!strcmp(rhs->s,"+")||!strcmp(rhs->s,"-"))){
                    long long c=(long long)rhs->r->numw; if(!strcmp(rhs->s,"-")) c=-c;
                    if(c>=-1093&&c<=1093){ emit_ri("ADDI", tg->reg, tg->reg, c); return tg->reg; }
                }
                /* x = x * 小常量：加法链比 MUL 快一个数量级（浮点让路，见 fast_int_ok） */
                if(fast_int_ok
                   && rhs->k==N_BIN&&!strcmp(rhs->s,"*")&&rhs->l&&rhs->l->k==N_VAR&&
                   !strcmp(rhs->l->s,lv->s)&&rhs->r&&rhs->r->k==N_NUM){
                    long long c=(long long)rhs->r->numw;
                    if(num_fits_ll(rhs->r)&&c!=0&&c!=1&&c!=-1&&mul_chain_cost(c)<=12){
                        int t=tacq();
                        mul_const_into(t,tg->reg,c<0?-c:c);
                        if(c<0) emit_rr("SUB", t, ZERO, t);
                        emit_ri("ADDI", tg->reg, t, 0);
                        CG.TDN=0;
                        return tg->reg;
                    }
                }
                /* x = x op y（只取无符号/移位歧义的 + -；& | ^ 走通用路径的适配层）。
                 * 浮点让路（见 fast_int_ok——复合赋值浮点必须走 eval_bin F 算术）。 */
                if(fast_int_ok
                   && rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&!strcmp(rhs->l->s,lv->s)&&rhs->r){
                    const char*op=rhs->s;
                    if(!strcmp(op,"+")||!strcmp(op,"-")){
                        int b=eval(rhs->r);
                        emit_rr(binop_insn(op), tg->reg, tg->reg, b);
                        CG.TDN=0;
                        return tg->reg;
                    }
                }
                /* x = 另一个常驻变量 */
                if(rhs->k==N_VAR){
                    LocVar*sv=findloc(rhs->s);
                    /* B4-0 bug B：整浮类型不匹配时不能裸 ADDI 拷 raw，须走下方通用路径
                     * 的 emit_fcvt_raw；同类型才可直拷。复数分量整数载荷同样排除。 */
                    Type*svt=expr_type_adt(rhs);
                    int rf=svt?type_is_float_t(svt):0;
                    int lf=lvty?type_is_float_t(lvty):0;
                    int tmismatch=rf!=lf && !type_is_complex_t(lvty)
                                  && !type_is_complex_t(svt)
                                  && type_kind(lvty)!=TY_PTR && type_kind(lvty)!=TY_ARRAY
                                  && !expr_has_cx_part(rhs);
                    if(!tmismatch && sv&&!sv->spilled&&sv->reg>0&&!(sv->adt&&type_kind(sv->adt)==TY_ARRAY)){   /* C2-b */
                        if(sv->reg!=tg->reg) emit_ri("ADDI", tg->reg, sv->reg, 0);
                        return tg->reg;
                    }
                }
            }
        }
        int v=eval(n->r);                                /* 值（也可能是左值地址的来源） */
        int d1=CG.TDN;
        /* B4-0 bug B：赋值通用路径整浮转换（i=a 的 f2i / a=i 的 i2f）。
         * 声明初始化在 gen_init_at 已接；赋值语句此前缺此步，静默把 TF45 raw 当整数存。
         * 变量快路径已在上方对类型不匹配跳过，落到这里统一转换。
         * 只处理右值类型 adt 可靠的裸标量/算术形态——N_IF 三目、N_INITLIST 复合字面量的
         * expr_type_adt 不可靠（实测 cond?a:b / (double){a} 误报 int，误转 i2f 错编），
         * 复数分量左值是「视图 double、载荷整数」，也不能转。这些形态各自语义已闭环。 */
        {
            Type*rt=expr_type_adt(n->r);
            int rf=rt?type_is_float_t(rt):0;
            int lf=lvty?type_is_float_t(lvty):0;
            int rk=n->r?n->r->k:-1;
            int rsafe=(rk==N_VAR||rk==N_BIN||rk==N_NUM||rk==N_CALL
                       ||rk==N_DEREF||rk==N_INDEX||rk==N_MEMBER||rk==N_UN||rk==N_CAST);
            if(rf!=lf && lvty && rsafe && !type_is_complex_t(lvty) && !type_is_complex_t(rt)
               && type_kind(lvty)!=TY_PTR && type_kind(lvty)!=TY_ARRAY
               && !expr_has_cx_part(n->r) && !expr_has_cx_part(lv)){
                /* B4-d：目标是 _Bool 时用真值（非零即真，C 6.3.1.2），不向零截断——0.5 截成 0 会把真值丢掉
                 * （基线实测 b=0.5 得 0）。_Bool 局部变量恒走帧槽（collect_decls 的 spilled 判据），
                 * 上面的变量快路径见不到 _Bool 左值，所以浮点 → _Bool 只有这一处；复数分量已在上面的条件里排除 */
                v=(type_kind(lvty)==TY_BOOL)?emit_ftruth(v,d1):emit_fcvt_raw(v,lf?1:0,d1);
            }
        }
        if(lv->k==N_VAR){
            LocVar*l=findloc(lv->s);
            Global*gg=!l?global_find(lv->s):NULL;
            if(l&&l->is_static) store_glob(v,l->g);
            else if(gg) store_glob(v,gg);
            else if(!l){
                /* 赋值目的未声明：store 静默丢弃比零页更隐蔽，必须报错 */
                fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                exit(2);
            }
            else if(l->spilled){ store_off(v,8,l->off,l->adt); }
            else if(l->reg!=v) emit_ri("ADDI", l->reg, v, 0);
        } else if(lv->k==N_DEREF){
            Type *bt=expr_type_adt(lv->e);
            Type *ty=bt?type_base(bt):NULL;
            int pa=eval(lv->e);
            if(ty) store_mem(v,pa,0,ty);
            else store_mem(v,pa,0,slot_int_t());
        } else if(lv->k==N_INDEX||lv->k==N_MEMBER){
            Type *ty=expr_type_adt(lv);
            int pa=addr_of(lv);
            if(ty) store_mem(v,pa,0,ty);
            else store_mem(v,pa,0,slot_int_t());
        } else {
            int pa=eval(lv);
            emit_ldst("SW", v, 0, pa);
        }
        CG.TDN=d1;                                          /* 丢弃地址临时，保留值 */
        if(lvty&&type_kind(lvty)==TY_BITINT){
            /* v 可能是常驻寄存器（右侧是寄存器变量）——不能就地改，先拷进临时 */
            if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI", c, v, 0); v=c; }
            bitint_canon_t(lvty,v);
        }
        v=bool_canon_value(lvty,v);
        return v;
    }
    case N_POSTINC: {
        /* 后缀：表达式值为【旧值】，副作用是 +d 写回。
         * 0.1.20：指针 ++/-- 必须按 pointee 大小缩放（p++ 曾直接 +1，
         * 指针到 typedef struct 的表遍历每次只走 1 tryte → find_inst 全 miss）。 */
        Node*lv=n->e; int d=(int)n->numw;
        require_lvalue(lv,n->slen);
        /* B4-d: 浮点标量 ++/-- 走 float_incdec（结果 = 旧值） */
        {   int rv; if(float_incdec(lv,d<0,1,&rv)) return rv; }
        int oldv;
        if(lv->k==N_VAR){
            LocVar*l=findloc(lv->s);
            oldv=tacq();
            if(!l){
                Global*gg=global_find(lv->s);
                if(!gg){
                    fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                    exit(2);
                }
                {
                    load_glob(oldv,gg);
                    int r2=tacq();
                    inc_step_add(r2,oldv,NULL,gg,d);
                    store_glob(r2,gg);
                    return oldv;
                }
            } else if(l->is_static){
                load_glob(oldv,l->g);
                int r2=tacq();
                inc_step_add(r2,oldv,l,NULL,d);
                store_glob(r2,l->g);
                return oldv;
            } else if(!l->spilled){
                emit_ri("ADDI", oldv, l->reg, 0);
                inc_step_add(l->reg,l->reg,l,NULL,d);
            } else {
                load_off(oldv,8,l->off,l->adt);
                int r2=tacq();
                inc_step_add(r2,oldv,l,NULL,d);
                store_off(r2,8,l->off,l->adt);
            }
            return oldv;
        }
        Type *ty=expr_type_adt(lv);
        int step=d;
        if(type_is_ptr_t(ty)){
            Type *et=type_base(ty);
            int es=et?(int)type_size(et):9; if(es<=0) es=9;
            step=d*es;
        }
        int pa=(lv->k==N_MEMBER||lv->k==N_INDEX||lv->k==N_DEREF)?addr_of(lv):eval(lv);
        oldv=tacq();
        if(ty) load_mem(oldv,pa,0,ty); else load_mem(oldv,pa,0,slot_int_t());
        int r2=tacq();
        emit_ri("ADDI", r2, oldv, step);
        if(ty) store_mem(r2,pa,0,ty); else store_mem(r2,pa,0,slot_int_t());
        return oldv;
    }
    case N_PREINC: {
        Node*lv=n->e; int d=(int)n->numw;
        require_lvalue(lv,n->slen);
        /* B4-d: 浮点标量 ++/-- 走 float_incdec（结果 = 新值） */
        {   int rv; if(float_incdec(lv,d<0,0,&rv)) return rv; }
        if(lv->k==N_VAR){
            LocVar*l=findloc(lv->s);
            int r=tacq();
            if(!l){
                Global*gg=global_find(lv->s);
                if(!gg){
                    fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                    exit(2);
                }
                load_glob(r,gg);
                inc_step_add(r,r,NULL,gg,d);
                store_glob(r,gg); if(gg->adt) bitint_canon_t(gg->adt,r); r=bool_canon_value(gg->adt,r); return r;
            } else if(l->is_static){
                load_glob(r,l->g);
                inc_step_add(r,r,l,NULL,d);
                store_glob(r,l->g); if(l->adt) bitint_canon_t(l->adt,r); r=bool_canon_value(l->adt,r); return r;
            } else if(!l->spilled){
                inc_step_add(l->reg,l->reg,l,NULL,d);
                if(l->reg!=r) emit_ri("ADDI", r, l->reg, 0);
            } else {
                load_off(r,8,l->off,l->adt);
                inc_step_add(r,r,l,NULL,d);
                store_off(r,8,l->off,l->adt);
            }
            if(l->adt) bitint_canon_t(l->adt,r);
            return bool_canon_value(l->adt,r);
        }
        Type *ty=expr_type_adt(lv);
        int step=d;
        if(type_is_ptr_t(ty)){
            Type *et=type_base(ty);
            int es=et?(int)type_size(et):9; if(es<=0) es=9;
            step=d*es;
        }
        int pa=(lv->k==N_MEMBER||lv->k==N_INDEX||lv->k==N_DEREF)?addr_of(lv):eval(lv);
        int r=tacq();
        if(ty) load_mem(r,pa,0,ty); else load_mem(r,pa,0,slot_int_t());
        emit_ri("ADDI", r, r, step);
        if(ty) store_mem(r,pa,0,ty); else store_mem(r,pa,0,slot_int_t());
        if(ty) bitint_canon_t(ty,r);
        return bool_canon_value(ty,r);
    }
    default: break;
    }
    return -1;
}
static int eval_call(Node*n,int d0){
    switch(n->k){
    case N_CALL: {
        int nargs=n->cx->nargs;
        int sn=syscall_no(n->s);
        /* __builtin_tri_lit(x, a)：Post 文字运算直发（2026-11-23 内建，与
           tri-tcc 同名同语义；ternary-isa-design.md §6.1）。a 编译期常量
           0..2；超界/非常量诚实报错（exit 2 口径）。结果类型同 x（词级 int）。 */
        if(!strcmp(n->s,"__builtin_tri_lit")){
            Node *xa;
            if(nargs!=2){ fprintf(stderr,"UNSUPPORTED: __builtin_tri_lit expects 2 args\n"); exit(2); }
            xa=n->cx->args[1];
            if(xa->k!=N_NUM || xa->numw<0 || xa->numw>2){
                fprintf(stderr,"UNSUPPORTED: __builtin_tri_lit expects constant a in 0..2\n");
                exit(2);
            }
            {
                int r=eval(n->cx->args[0]);
                int d=tacq();
                emit_tlit((int)xa->numw,d,r);
                /* 结果在临时寄存器而非 a0——return 语境的 A0_DIRECT 必须清零，
                   否则 return-gen 跳过 a0 拷贝（return 直返 0 实证）。 */
                CG.A0_DIRECT = 0;
                return d;
            }
        }
        /* 间接调用：(*fp)(...) / (fn)(...) 形态，n->s=="(*target)"，
         * 目标表达式在 n->e。返回类型按 int（无签名信息）。 */
        int indirect = (n->s[0]=='(') && strstr(n->s,"target")!=NULL;
        /* 裸名形态的间接调用：`p(...)` 里的 p 不是函数而是局部/全局 fn-ptr 变量
           （解析期无法区分，这里按与下方三级解析相同的判据识别） */
        int via_var = 0;
        if(sn<0&&!indirect){
            int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),n->s)) break;
            via_var = (k==SYM.NFN) && (findloc(n->s)!=NULL || global_find(n->s)!=NULL);
        }
        if(sn<0&&!indirect&&!via_var) call_arity_check(n->s,nargs,(int)n->numw);
        /* 返回 struct 的调用走 sret：a0 = 本帧里那块返回缓冲的地址，
         * 实参寄存器窗口整体后移一位；调用完成后 a0 会把缓冲地址带回来。C2-a：判定改 sret_target（语义优先，回退串）。 */
        int sret, abase; { Type*rtt=call_ret_adt(n);
          sret = (sn<0) && struct_of(rtt)!=NULL; abase = sret?1:0; }
        int nreg  = 8-abase;
        /* "return f(...) 结果直留 a0"这个标记只对本层调用有效。实参里还有嵌套调用时
         * 内层调用会跟着跳过 `ADDI r, a0, 0`，把寄存器池里一个失效的旧值当返回值存下去。
         * 实测（修复前）：`return f(g(3),g(4))` 返回 0 而不是 34，且编译期毫无提示。
         * 2026-11-19 由契约测试的 f(g(),h()) 用例查出来。 */
        int direct_here = CG.A0_DIRECT;
        CG.A0_DIRECT = 0;
        /* 1) 活跃临时全部落栈：被调者会破坏 t 系列寄存器。索引=深度，嵌套不会互相覆盖。 */
        for(int i=0;i<d0;i++) store_off(CG.TPOOL[i], 8, CG.CSAVE_OFF+i*9, slot_int_t());
        /* 快路径：实参全是常量或标量变量、不超过寄存器窗口且非变参时，
           直接装进 a 寄存器，省掉"先写暂存区再读回"的两趟访存。 */
        /* 间接调用：被调签名在调用点不可知（fn-ptr 声明的形参表不入类型串）——
           一律按变参布置参数块（t6 = 块基址）。定参被调方忽略 t6，无副作用；
           实测（修复前）：`int (*p)(int,...)=add; p(3,1,2,3)` 静默读垃圾返回 0。 */
        int fast = (sn<0)&&nargs<=nreg&&!fn_is_variadic(n->s)&&!indirect&&!via_var;
        for(int i=0;i<nargs&&fast;i++){
            Node*arg=n->cx->args[i];
            if(arg->k==N_NUM) continue;
            /* struct 实参必须传地址，不能读第一个字，故不进快路径 */
            if(arg->k==N_VAR){ LocVar*v=findloc(arg->s); if(v&&!(v->adt&&type_kind(v->adt)==TY_ARRAY)&&!struct_of(v->adt)) continue; }   /* C2-b */
            fast=0;
        }
        /* DEF-F2BOOL-CAST-01：_Bool 形参的浮点实参需要真值转换，不走直接装载快路径。
         * B4-e：形参类型与实参浮点性不同（标量整浮转换）的实参也走慢路径——
         * 快路径直接 ADDI/装载原始值，不会发射 FCVT。 */
        for(int i=0;i<nargs&&fast;i++){
            Type*pa=call_param_adt(n,i);
            if(!pa) continue;
            Node*arg=n->cx->args[i];
            if(type_kind(pa)==TY_BOOL){
                Type*at=expr_type_adt(arg);
                if(at&&type_is_float_t(at)&&!expr_has_cx_part(arg)) fast=0;
            } else if(float_conv_ok(arg,NULL,NULL,pa))
                fast=0;
        }
        if(fast){
            for(int i=0;i<nargs;i++){
                Node*arg=n->cx->args[i];
                if(arg->k==N_NUM){ load_imm128(10+abase+i,arg->numw); continue; }
                LocVar*v=findloc(arg->s);
                if(!v && getenv("TRV_ASM_DEBUG"))
                  fprintf(stderr,"[asm-debug] fast-arg %d: 名字 %s findloc 未中\n",i,arg->s);
                if(!v){
                    /* 函数名实参 → 符号 &name（fn-ptr 传参，导入函数同支持）；
                       真未声明 → 诚实报错（原静默 ADDI 0 是零页风险） */
                    if(is_known_fn(arg->s))
                        emit_ri_sym("ADDI", 10+abase+i, ZERO, arg->s);
                    else{
                        fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",arg->s);
                        exit(2);
                    }
                }
                else if(v->is_static) load_glob(10+abase+i, v->g);
                else if(!v->spilled&&v->reg>0){ if(v->reg!=10+abase+i) emit_ri("ADDI", 10+abase+i, v->reg, 0); }
                else load_off(10+abase+i, 8, v->off, v->adt);
            }
            if(sret){ addr_add_off(10, 8, CG.SRET_BASE+n->cx->sret_off); }
            if(indirect){
                /* 间接调用：目标表达式装临时寄存器再 JALR */
                int tr=call_target_reg(n->e);
                emit_jalr0(RA,tr);
            } else {
                /* 被调名三级解析（同慢路径）：
                 * 1) FNS 有体 → 直发 JAL；
                 * 2) 局部/形参/全局同名（fn-ptr 变量）→ 读槽 JALR；
                 * 3) 原型登记名 / 隐式声明（C89，跨单元后链）→ 符号直发 JAL。
                 * 勿走 eval(N_VAR)——未声明闸门会 exit(2)，切断 C89 隐式
                 * 声明的跨单元调用（musl_wide 批量 29 失败实证）。 */
                int known = 0;                 /* 1=FNS 直发 2=符号直发 3=fn-ptr 变量 */
                { int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),n->s)){known=1;break;} }
                if(!known && (findloc(n->s)||global_find(n->s))) known=3;
                if(!known) known=2;
                if(known==3){
                    Node*fnv=nnew(N_VAR); fnv->s=n->s; fnv->synth=1;
                    int tr=eval(fnv);
                    emit_jalr0(RA,tr);
                } else emit_jal(RA, n->s);
            }
        } else {
            int arg_stage = CG.ARG_OFF + n->cx->argblk * CG.ARG_SZ;   /* 本调用深度的独立暂存块 */
            /* 被调目标里含调用的间接调用先取被调地址（M2-3a B1）：目标可以是调用（pick(0)(4)）或含调用的
             * 表达式，放到实参之后再求值会踩掉已布置好的实参寄存器（实测 pick(0) 把 a0 改成 0，
             * inc(4) 读到垃圾得 21）。地址所在临时在求值实参期间保持活跃（TN 不低于它）：实参里的嵌套
             * 调用照常保存/恢复它。目标不含调用的保持原顺序，生成的指令与此前逐字节相同。 */
            int trg=-1, tkeep=0;
            int tfirst = indirect && has_any_call(n->e);
            if(tfirst){
                trg=call_target_reg(n->e);
                tkeep=1;
                if(trg==T6){                /* t6 随后要放参数块基址：先挪走 */
                    int t2=tacq(); emit_ri("ADDI", t2, T6, 0); trg=t2; tkeep=2;
                }
            }
            /* 2) 实参逐个求值后暂存（嵌套调用会破坏 a0-a7，故不能直接放进 a 寄存器）。
                struct 实参求值结果就是首地址（C 的按值传参由被调方入口拷贝实现）。 */
            for(int i=0;i<nargs;i++){
                Node*arg=n->cx->args[i];
                int r=eval(arg);
                /* DEF-F2BOOL-CAST-01：_Bool 形参收浮点实参时按真值（FEQ），
                 * 不把 raw 直接写进参数槽再靠 raw != 0 判真（-0.0 会错）。
                 * B4-e：其余标量整浮转换按形参类型发射 FCVT；判据与 fsem 共用
                 * float_conv_ok（指针/复数/聚合体已被语义层拒，不会到这里）。
                 * 形参类型经 call_param_adt 取——间接调用在签名已知时同样适用。 */
                { Type*pa=call_param_adt(n,i);
                  if(pa){
                      Type*at=expr_type_adt(arg);
                      if(type_kind(pa)==TY_BOOL){
                          if(at&&type_is_float_t(at)&&!expr_has_cx_part(arg))
                              r=emit_ftruth(r,CG.TDN);
                      } else if(float_conv_ok(arg,NULL,NULL,pa))
                          r=emit_fcvt_raw(r,type_is_float_t(pa),CG.TDN);
                  } }
                store_off(r, 8, arg_stage+i*9, slot_int_t());
                CG.TDN=d0+tkeep;
            }
            /* 变参或被调函数形参超过寄存器窗口：参数块在帧内连续排布，块基址进 t6。
               块放在帧内（而不是 sp 之下）是为了不与已求值的实参暂存区互相踩踏。 */
            int need_block = (sn<0) && (fn_is_variadic(n->s)||indirect||via_var||nargs>nreg);
            if(need_block) addr_add_off(31, 8, arg_stage);
            for(int i=0;i<nargs&&i<nreg;i++) load_off(10+abase+i, 8, arg_stage+i*9, slot_int_t());
            if(sn>=0){ load_imm(A7,sn); emit0("ECALL"); }
            else {
                if(sret){ addr_add_off(10, 8, CG.SRET_BASE+n->cx->sret_off); }
                if(indirect){
                    int tr=tfirst?trg:call_target_reg(n->e);
                    /* 目标寄存器若恰是 t6，会冲掉刚布置的参数块基址——先挪走再重建 */
                    if(!tfirst&&need_block&&tr==T6){ int t2=tacq(); emit_ri("ADDI", t2, T6, 0);
                        addr_add_off(T6, 8, arg_stage); tr=t2; }
                    emit_jalr0(RA,tr);
                } else {
                    /* 被调名三级解析（2026-11-22 未声明标识符专项重构）：
                     * 1) FNS 有体 → 直发 JAL（本编译单元可见定义）；
                     * 2) 局部/形参/全局同名 → 函数指针语义，读变量槽 JALR
                     *    （形参 fn-ptr 调用，如 qsort 的 cmp——不得被原型抢注）；
                     * 3) 原型登记名 / 隐式声明（C89）→ 符号直发 JAL：
                     *    .trvo 文本导出在导入期由被调方定义解析；
                     *    可执行链接由 scan_undef 兜底报 undefined reference。
                     * 坑实录：旧路径对 FNS 查无的名字合成 N_VAR 走静默兜底——
                     * 原型-only 调用（qsort_tri 的 memcpy）被编译成消失/跳错
                     * 目标的垃圾码，测试未踩到该分支故长期潜伏。 */
                    int known = 0;                 /* 1=FNS 直发 2=符号直发 3=fn-ptr 变量 */
                    { int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),n->s)){known=1;break;} }
                    if(!known && (findloc(n->s)||global_find(n->s))) known=3;
                    if(!known) known=2;            /* 原型登记名 / 隐式声明 */
                    if(known==3){
                        Node*fnv=nnew(N_VAR); fnv->s=n->s; fnv->synth=1;
                        int tr=eval(fnv);
                        emit_jalr0(RA,tr);
                    } else emit_jal(RA, n->s);
                }
            }
        }
        /* 3) 恢复活跃临时，结果取回 */
        CG.A0_DIRECT = direct_here;                 /* 本层才是"直通 a0"的对象 */
        /* 活跃临时 ≥8 个时 TPOOL[7]==a0 本身是活跃临时：按序恢复会把 a0 里的
           返回值冲掉（2026-12-05 嵌套复合赋值契约挖出；纯表达式同样中招：
           `v[0]+(v[1]+…+(v[7]+f()))` 宿主 136、trirv_cc 44，HEAD 即错）。
           先恢复其余临时 → 返回值挪进新临时 → 最后恢复 a0 原值。
           A0_DIRECT（return f(...)）时活跃临时已无人使用，a0 原值不恢复。 */
        int a0ix=-1; for(int i=0;i<d0;i++) if(CG.TPOOL[i]==10){ a0ix=i; break; }
        for(int i=0;i<d0;i++) if(i!=a0ix) load_off(CG.TPOOL[i], 8, CG.CSAVE_OFF+i*9, slot_int_t());
        int r=tacq();
        if(!CG.A0_DIRECT) emit_ri("ADDI", r, 10, 0);   /* return f() 时 a0 已是结果 */
        if(a0ix>=0&&!CG.A0_DIRECT) load_off(10, 8, CG.CSAVE_OFF+a0ix*9, slot_int_t());
        return r;
    }
    case N_VASTART: {
        LocVar*ab=findloc("__argbase");
        if(!ab){ fprintf(stderr,"UNSUPPORTED: va_start outside variadic function\n"); exit(2); }
        int pa=addr_of(n->e);
        int r=tacq();
        load_off(r, 8, ab->off, slot_int_t());
        if(CG.NFIXED) emit_ri("ADDI", r, r, CG.NFIXED*9);
        emit_ldst("SW", r, 0, pa);
        emit_ri("ADDI", r, ZERO, 0);
        return r;
    }
    case N_VAARG: {
        int pa=addr_of(n->e);
        int c=tacq(), v=tacq();
        emit_ldst("LW", c, 0, pa);
        load_mem(v,c,0,n->cx?n->cx->fty:NULL);
        emit_ri("ADDI", c, c, 9);
        emit_ldst("SW", c, 0, pa);
        emit_ri("ADDI", CG.TPOOL[d0], v, 0);
        CG.TDN=d0+1;
        return CG.TPOOL[d0];
    }
    case N_VAEND: { int r=tacq(); emit_ri("ADDI", r, ZERO, 0); return r; }
    default: break;
    }
    return -1;
}
static int eval_r(Node*n){
    if(!n||n->k==N_ERR){ int r=tacq(); emit_ri("ADDI", r, ZERO, 0); return r; }   /* 毒化表达式按 0（出错不进代码生成，此路不可达） */
    int d0=CG.TDN;
    switch(n->k){
    case N_COMPOUND: return eval_compound(n,d0);
    case N_NUM: case N_STR: case N_SIZEOF: case N_VAR: case N_UN:
    case N_DEREF: case N_ADDR: case N_INDEX: case N_MEMBER:
        return eval_leaf(n);
    case N_BIN: return eval_bin(n,d0);
    case N_ASSIGN: case N_POSTINC: case N_PREINC: return eval_store(n);
    case N_CALL: case N_VASTART: case N_VAARG: case N_VAEND: return eval_call(n,d0);
    case N_CAST: return eval_cast(n,d0);
    case N_DOWHILE:
    case N_IF: {
        /* 表达式层的三目 cond ? a : b（parse_expr 产 N_IF）。
         * 语句层的 if/else 也走这里（gen_stmt 直接处理，不进 eval）。
         * 生成：cond 假 -> else；then；跳末尾；else：els。 */
        char*els=newlbl("tern_els"),*end=newlbl("tern_end");
        gen_brfalse(n->cond,els);
        /* 结果统一落 TPOOL[d0]：两边求值后显式搬运。
         * 注意 eval 可能返回常驻寄存器（不占临时池），此时 dstof 会
         * tacq 一个未初始化的临时——必须先 ADDI 到 TPOOL[d0] 再用。 */
        int d=CG.TPOOL[d0];
        CG.TDN=d0+1;                          /* 预留结果槽 */
        Type*tcrt=bitint_result_t(expr_type_adt(n->then),expr_type_adt(n->els)); /* 两臂都是位精度：按常用算术转换回绕；与 int 混合则按 int（clang 实测 c?x:9 得 9） */
        Type*trt=expr_type_adt(n);            /* B4-e：结果类型（两臂常用算术转换）——选中臂按它转换 */
        int a=eval(n->then);
        if(a!=d) emit_ri("ADDI", d, a, 0);
        if(trt&&float_conv_ok(n->then,NULL,NULL,trt))
            d=emit_fcvt_raw(d,type_is_float_t(trt),d0);   /* B4-e：int 臂 → 浮点结果 */
        if(tcrt) bitint_canon_t(tcrt,d);
        emit_jal(ZERO, end);
        lbl(els);
        int b=eval(n->els);
        if(b!=d) emit_ri("ADDI", d, b, 0);
        if(trt&&float_conv_ok(n->els,NULL,NULL,trt))
            d=emit_fcvt_raw(d,type_is_float_t(trt),d0);
        if(tcrt) bitint_canon_t(tcrt,d);
        lbl(end);
        CG.TDN=d0+1;
        return d;
    }
    default:
        too_deep(2);
        return -1;
    }
}

/* 初始化列表：把 {…} 铺到 s0+off 开始的连续槽位。
   slot 是本层"已填充的标量槽"游标，用于 C 的扁平初始化语义。
   M3-3b B2：只按 Type*（展开步 InitStep 不再带类型串）。 */
static void gen_init_at(Type*adt,int off,Node*init,int*slot);

/* U4-b：目标类型是否含复数载体（递归 + 环检测，见 docs/U4-PREFLIGHT.md §2）。
 * 复数在内存层是 re/im 整数载荷，含复数的初始化整体跳过 FCVT、回退 U2 行为。
 * 判据放在展开入口（叶子 adt 已是标量 double、看不到复数来源）。
 * A+B 方案：visited 指针集判环（Type 经 intern 驻留、指针即身份；环命中只停该分支，
 * 兄弟继续）+ 深度上限 16 兜底。depth=16 是实证值：mx455 的 40 层匿名 struct 每层是
 * 不同 Type 指针、visited 判不住同构环，depth=32 实测指数爆炸 167s（16→0.5s、20→1.0s、
 * 24→1.6s、32→167s）；16 覆盖全部嵌套复数形态（≤4 层）留 4× 余量，mx455 回 0.5s。
 * seen 放栈上不进堆峰值；复数命中优先于环判（先验真再判环）。 */
static int type_has_complex_r(Type*t,Type**seen,int nseen,int depth){
    if(!t||depth>16) return 0;                          /* B 兜底：深链截断（实证 16） */
    if(type_is_complex_t(t)) return 1;                  /* 命中即真，先于环判 */
    for(int i=0;i<nseen;i++) if(seen[i]==t) return 0;   /* A 判环：停该分支，兄弟继续 */
    if(nseen>=32) return 0;                             /* 容量保护 */
    seen[nseen]=t;
    int k=type_kind(t);
    if(k==TY_ARRAY) return type_has_complex_r(type_base(t),seen,nseen+1,depth+1);
    StructDef*sd=struct_of(t);
    if(sd) for(int i=0;i<sd->nm;i++)
        if(type_has_complex_r(slot_adt(sd,i),seen,nseen+1,depth+1)) return 1;
    return 0;
}
static int type_has_complex(Type*t){
    Type*seen[32];                                      /* 栈上，不改堆峰值 */
    return type_has_complex_r(t,seen,0,0);
}

static void gen_init_list_node(Type*adt,int off,Node*init){
    /* 展开（与静态期 init_encode 同一份）后逐步生成；ISTEPS 在生成期间可能被嵌套的
       复合字面量再追加（realloc 会搬家），所以按值取步、只走到本次的终点。 */
    int n0=init_list_expand(adt,off,init), n=SYM.NISTEP;
    SYM.ICONSUME_DEPTH++;                            /* 生成中若再展开（嵌套复合字面量）只能追加 */
    for(int i=n0;i<n;i++){
        InitStep st=SYM.ISTEPS[i]; int sub=0;
        gen_init_at(st.adt, st.off, st.item, &sub);
    }
    SYM.ICONSUME_DEPTH--;
}

static void gen_init_at(Type*adt,int off,Node*init,int*slot){
    if(init&&init->k==N_INITLIST){
        /* U3 收缩令：复数载体整体跳过 FCVT，re/im 仍按整数载荷搬运（U2 既有行为）。 */
        int cx_save=CG.IN_CX_INIT;
        if(type_has_complex(adt)) CG.IN_CX_INIT=1;
        gen_init_list_node(adt,off,init);
        CG.IN_CX_INIT=cx_save;
        return;
    }
    if(init&&init->k==N_STR&&init_str_check(adt,init)) return;   /* DEF-DIAG-STRLEAF-01：与静态期同一道检查；出过错的编译不落位 */
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type*el_t=adt; while(el_t&&type_kind(el_t)==TY_ARRAY) el_t=type_base(el_t);   /* C2-e1：最内层元素语义类型 */
        int es=(int)type_size(el_t);
        /* char 数组的字符串初始化（成员/元素位置：`struct S { char m[4]; } s = { "AB", 7 }`、
           `char m[2][3] = {"ab","cd"}`）：逐字符拷入 + 尾部补 NUL，与顶层声明同一做法。
           此前落到下面把串【地址】整字存进首元素（VM 实测 "AB" 得 85 0 0 0）。 */
        {   int isc=is_char_t(el_t);   /* C2-e1：char 系元素判定走语义 kind */
        if(init->k==N_STR&&isc){
            int dst=off+(*slot)*es;
            int ncopy=init->slen, cap=(es>0?(int)(type_size(adt)/es):0);   /* C2-e1：元素数 = 尺寸比 */
            if(ncopy>cap) ncopy=cap;                 /* 无 NUL 形态（C 标准 §6.7.9） */
            CG.TDN=CG.INIT_TDN_BASE;
            {   int sa=tacq();                      /* 全程驻留：TDN 停在 sa 之上，ch 每轮取同一临时 */
                { char sb[64]; snprintf(sb,sizeof(sb),"__strocc_%d",init->strsym); emit_ri_sym("ADDI", sa, ZERO, sb); }
                for(int b=0;b<ncopy;b++){
                    int ch=tacq();
                    emit_ldst("LB", ch, b, sa);
                    store_off(ch,8,dst+b,slot_char_t());
                } }
            for(int b=ncopy;b<cap;b++) store_off(0,8,dst+b,slot_char_t());
            return;
        } }
        store_off(eval(init), 8, off + (*slot)*es, el_t);   /* M3-3b B2：原此处的 ty_print(el_t) 结果从未被使用，删 */
        (*slot)++;
        return;
    }
    CG.TDN=CG.INIT_TDN_BASE; int r=eval(init);
    /* U3：标量初始化的整浮转换（int a=1.0 / double d=i）。eval(init) 得到的是
     * init 自身类型的载体（浮点=TF45 raw、整数=普通整数），与目标 adt 浮点性不同
     * 时经 FCVT 转换；聚合体拷贝路径（下方 struct_of 分支）不在此列。 */
    {
        Type*ivt=expr_type_adt(init);
        int ivf=ivt?type_is_float_t(ivt):0, taf=adt?type_is_float_t(adt):0;
        if(ivf!=taf && !type_is_complex_t(adt) && !CG.IN_CX_INIT
           && !(adt&&(type_kind(adt)==TY_PTR||type_kind(adt)==TY_ARRAY))
           && !expr_has_cx_part(init)){
            int d0=CG.TDN;
            /* DEF-F2BOOL-CAST-01：_Bool 目标 ← 浮点标量按真值（FEQ），不先截断 */
            if(ivf&&adt&&type_kind(adt)==TY_BOOL)
                r=emit_ftruth(r,d0);
            else
                r=emit_fcvt_raw(r, taf?1:0, d0);   /* 目标浮点←i2f，目标整数←f2i */
        }
    }
    /* 结构体目标 + 值类型为聚合体的表达式（`struct Q q = { p, 3 }`、`{ mk(1,2), 3 }`、
       `(struct Q){ (struct P){7,8}, 9 }`）：表达式的值是首地址，要从源地址整块拷入——与顶层
       声明 `struct P b = a;` 同一做法。此前走下面的 store_off，把源地址存进了第一个成员
       （静默错编：262162 0 3）。标量项不在此列（列表层的扁平续填已把标量送到叶子）。 */
    if(struct_of(adt)&&init_item_whole(init,adt)){   /* C2-e1；M3-3b B2：语义键 */
        int dst=tacq();
        addr_add_off(dst, 8, off);
        copy_words(dst,r,(long long)type_size(adt));
    } else store_off(r,8,off,adt);
    CG.TDN=CG.INIT_TDN_BASE;
}

/* 生成"cond 为假就跳到 lbl"的最短序列。
 * 关系运算的取反不需要先算出 0/1 再取反——把取反直接融进分支条件：
 *   i <= n  =>  SLT t, n, i ; BNE t, zero, end   （n<i 则退出）
 * 比 "SLT t,i,n ; SLTIU t,t,1 ; BEQ t,zero,end" 少一条，循环每轮都省。 */
static void gen_brfalse(Node*c,const char*lbl){
    int base=CG.TDN;                 /* 表达式内三目：保留外层活跃临时 */
    CG.TDN=base;
    if(c&&c->k==N_BIN){
        const char*op=c->s;
        int rel = !strcmp(op,"<")||!strcmp(op,">")||!strcmp(op,"<=")||
                  !strcmp(op,">=")||!strcmp(op,"==")||!strcmp(op,"!=");
        if(rel){
            /* B4-b: gen_brfalse 浮点 rel 分支。B4-a 只修了 eval_bin 值上下文，
             * 条件上下文此前仍走下方整数 SLT/SUB——负值 raw 序颠倒，`if(-3<-2)`
             * 静默取假（假绿，比拦截更危险）。浮点 rel 复用 eval(c) 的 B4-a
             * emit_fcmp_v 比较块得整数 0/1，再按「比较为真不跳、为假跳」分支。 */
            if(float_truth_ok(op, expr_type_adt(c->l), expr_type_adt(c->r))){
                int d=eval(c);                              /* 0/1，落 CG.TPOOL[base] */
                emit_branch("BEQ", d, ZERO, lbl);           /* 假(0)跳 lbl */
                CG.TDN=base;
                return;
            }
            int uns=type_is_uint_t(expr_type_adt(c->l))
                   ||type_is_uint_t(expr_type_adt(c->r));
            const char*SL=uns?"SLTU":"SLT";
            int a=eval(c->l);
            int b=eval(c->r);
            int d=in_tpool(a)? a : (in_tpool(b)? b : tacq());
            if(d!=CG.TPOOL[base]){ emit_ri("ADDI", CG.TPOOL[base], d, 0); d=CG.TPOOL[base]; }
            if(!strcmp(op,"<")){        emit_rr(SL, d, a, b); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,">=")){  emit_rr(SL, d, a, b); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,">")){   emit_rr(SL, d, b, a); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,"<=")){  emit_rr(SL, d, b, a); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,"==")){  emit_rr("SUB", d, a, b);       emit_branch("BNE", d, ZERO, lbl); }
            else {                      emit_rr("SUB", d, a, b);       emit_branch("BEQ", d, ZERO, lbl); }
            CG.TDN=base;
            return;
        }
    }
    int v=eval(c);
    /* B4-c：裸浮点真值（if(a) 等非 rel 形态）——emit_ftruth 走 FEQ(a,+0.0)，
     * -0.0 正确为假。复数分量（视图 double、载荷整数）排除——fsem 真值放行
     * 同口径，漏排会在无搬运槽时帧外写（复数正例实证）。 */
    if(float_truth_ok(NULL, expr_type_adt(c), NULL) && !expr_has_cx_part(c)){
        int d=emit_ftruth(v, base);
        emit_branch("BEQ", d, ZERO, lbl);
        CG.TDN=base;
        return;
    }
    emit_branch("BEQ", v, ZERO, lbl);
    CG.TDN=base;
}
/* gen_brtrue：条件为真跳 lbl（do-while 尾部判断用）。
 * 与 gen_brfalse 同构：关系运算直接取反分支，其余 SLTIU+BEQ 翻转。 */
static void gen_brtrue(Node*c,const char*lbl){
    int base=CG.TDN;                 /* 同 gen_brfalse：三目在表达式内不重置水位 */
    CG.TDN=base;
    if(c&&c->k==N_BIN){
        const char*op=c->s;
        int rel = !strcmp(op,"<")||!strcmp(op,">")||!strcmp(op,"<=")||
                  !strcmp(op,">=")||!strcmp(op,"==")||!strcmp(op,"!=");
        if(rel){
            /* B4-b: gen_brtrue 浮点 rel 分支。与 gen_brfalse 同构，浮点 rel 复用
             * eval(c) 的 emit_fcmp_v 结果（0/1），按「真跳、假不跳」分支。 */
            if(float_truth_ok(op, expr_type_adt(c->l), expr_type_adt(c->r))){
                int d=eval(c);                              /* 0/1 */
                emit_branch("BNE", d, ZERO, lbl);           /* 真(1)跳 lbl */
                CG.TDN=base;
                return;
            }
            int uns=type_is_uint_t(expr_type_adt(c->l))
                   ||type_is_uint_t(expr_type_adt(c->r));
            const char*SL=uns?"SLTU":"SLT";
            int a=eval(c->l);
            int b=eval(c->r);
            int d=in_tpool(a)? a : (in_tpool(b)? b : tacq());
            if(d!=CG.TPOOL[base]){ emit_ri("ADDI", CG.TPOOL[base], d, 0); d=CG.TPOOL[base]; }
            if(!strcmp(op,"<")){        emit_rr(SL, d, a, b); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,">=")){  emit_rr(SL, d, a, b); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,">")){   emit_rr(SL, d, b, a); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,"<=")){  emit_rr(SL, d, b, a); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,"==")){  emit_rr("SUB", d, a, b);       emit_branch("BEQ", d, ZERO, lbl); }
            else {                      emit_rr("SUB", d, a, b);       emit_branch("BNE", d, ZERO, lbl); }
            CG.TDN=base;
            return;
        }
    }
    int v=eval(c);
    if(float_truth_ok(NULL, expr_type_adt(c), NULL) && !expr_has_cx_part(c)){
        int d=emit_ftruth(v, base);
        emit_branch("BNE", d, ZERO, lbl);
        CG.TDN=base;
        return;
    }
    emit_branch("BNE", v, ZERO, lbl);
    CG.TDN=base;
}

/* P3 VLA 运行时分配（栈向上）：基址对齐到 9，size/stride 落隐式槽，
 * 分配量按 9 对齐抬高 sp；返回/函数尾声由 s0 统一恢复。 */
static void gen_vla_decl(Node*n,int i,LocVar*v){
    Node **dims=n->dx->dvla_dims[i];
    int nd=v->vla_ndims, elem=v->vla_elem;
    if(nd<1||nd>8){ fprintf(stderr,"UNSUPPORTED: VLA with %d dimensions\n",nd); exit(2); }
    int accoff=v->off+18+9*nd;          /* 累加器槽 */
    int a=tacq(); load_imm(a,elem);
    store_off(a,8,accoff,slot_int_t()); CG.TDN=0;
    for(int l=nd-1;l>=0;l--){
        int d=eval(dims[l]);
        int acc=tacq();
        load_off(acc,8,l==nd-1?accoff:(v->off+18+9*(l+1)),slot_int_t());
        emit_rr("MUL", acc, acc, d);
        store_off(acc,8,v->off+18+9*l,slot_int_t());
        CG.TDN=0;
    }
    int total=tacq(); load_off(total,8,v->off+18,slot_int_t());
    store_off(total,8,v->off+9,slot_int_t());
    int base=tacq();
    emit_ri("ADDI", base, SP, 8);
    load_imm(SCRATCH,9);
    emit_rr("DIV", base, base, SCRATCH);
    emit_rr("MUL", base, base, SCRATCH);
    store_off(base, 8, v->off, slot_int_t());
    int al=tacq();
    emit_ri("ADDI", al, total, 8);
    emit_rr("DIV", al, al, SCRATCH);
    emit_rr("MUL", al, al, SCRATCH);
    emit_rr("ADD", SP, base, al);
    CG.TDN=0;
}
static int ends_with_return(Node*n){
    if(!n) return 0;
    if(n->k==N_RETURN) return 1;
    if(n->k==N_BLOCK&&n->lx->nitems>0) return ends_with_return(n->lx->items[n->lx->nitems-1]);
    return 0;
}

static void ngtlbl(char tab[][64], const char*s){
    for(int i=0;i<(tab==CG.GOTOL?CG.NGOTOL:CG.NGOTOG);i++)
        if(!strcmp(tab[i],s)) return;
    strcpy(tab[tab==CG.GOTOL?CG.NGOTOL++:CG.NGOTOG++],s);
}
static void goto_check(void){
    for(int i=0;i<CG.NGOTOG;i++){
        int found=0;
        for(int j=0;j<CG.NGOTOL;j++) if(!strcmp(CG.GOTOG[i],CG.GOTOL[j])){found=1;break;}
        if(!found){ fprintf(stderr,
            "undefined label '%s' for goto\n", CG.GOTOG[i]); exit(1); }
    }
}

/* B4-e：return 表达式与当前函数返回类型之间是否需要整浮转换（_Bool 目标按真值，
 * 不算）。A0_DIRECT 只在不需要转换时启用——否则被调结果直接留在 a0，浮点函数会
 * 把整数 raw 当 TF45 返回（T20 的红锁形态）。 */
/* DEF-CAST-NARROW-RET-01：返回类型是窄类型（char / __tbool / __tint2）时，
 * 结果必须先归一才能交给调用方；直返调用结果的 a0 快路径要为此让路。 */
static int ret_narrow_needed(void){
    int k;
    if(!CG.FUNC_RET_ADT) return 0;
    k=type_kind(CG.FUNC_RET_ADT);
    return k==TY_CHAR||k==TY_TBOOL||k==TY_TINT2;
}
static int ret_conv_needed(Node *expr){
    Type *re;
    if(!expr||!CG.FUNC_RET_ADT||CG.FUNC_RET_BOOL) return 0;
    if(expr_has_cx_part(expr)) return 0;
    re=expr_type_adt(expr);
    if(!re) return 0;
    return type_is_float_t(re)!=type_is_float_t(CG.FUNC_RET_ADT);
}

static void gen_stmt(Node*n){
    if(++SYM.PDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"statement AST too deep on gen (>%d)\n",AST_DEPTH_MAX); exit(1); }
    gen_stmt_r(n);
    SYM.PDEPTH--;
}
static void gen_stmt_r(Node*n){
    if(!n) return;
    switch(n->k){
    case N_BLOCK: {
        int save=CG.CUR_SCOPE;
        if(n->scope) CG.CUR_SCOPE=n->scope;
        int mkix=(n->scope>0&&n->scope<256)?CG.VLA_MARK[n->scope]:-1;
        LocVar*mark=mkix>=0?&CG.LOC[mkix]:NULL;
        if(mark){ int r=tacq(); emit_ri("ADDI", r, SP, 0);
                  store_off(r,8,mark->off,slot_int_t()); CG.TDN=0; }
        /* 2026-12-05：标记栈改动态——此前定长 64，超深嵌套静默跳过 push 却照常
         * pop，深度记账漂移，break/continue 的 VLA sp 回卷会取错标记 */
        GROW(CG.BLKMARK,CG.CAPBLKM,CG.NBLK,LocVar*);
        CG.BLKMARK[CG.NBLK++]=mark;
        for(int i=0;i<n->lx->nitems;i++) gen_stmt(n->lx->items[i]);
        if(CG.NBLK>0) CG.NBLK--;
        if(mark){ int r=tacq(); load_off(r,8,mark->off,slot_int_t());
                  emit_ri("ADDI", SP, r, 0); CG.TDN=0; }
        CG.CUR_SCOPE=save;
        break;
    }
    case N_LABEL: lbl(n->s); ngtlbl(CG.GOTOL,n->s); break;
    case N_GOTO:  emit_jal(ZERO, n->s); ngtlbl(CG.GOTOG,n->s); break;
    case N_SWITCH: {
        /* switch 生成：cond 求值 → 逐 case BEQ 跳转；无匹配跳 default/end；
         * case 体顺序生成（fall-through）；break 落 end。 */
        int save=CG.CUR_SCOPE;
        int cv=eval(n->cond);
        if(n->scope) CG.CUR_SCOPE=n->scope;   /* case 体声明属于 switch 作用域 */
        int cbase=CG.TDN;              /* 保持 cv 存活；case 常量临时用深层槽 */
        char*end=newlbl("swend");
        /* switch 占 break 栈一层；continue 目标沿用外层循环的记录，块栈回卷
         * 以 switch 入口为界（2026-12-05 根修：此前只压 LOOPEND——switch 内
         * continue 取到 LOOPCONT[NLOOP-1]=未初始化槽 → 跳垃圾标签，VM 静默
         * exit 0；break 则把 sp 回卷到外层循环入口，误释放循环体内 switch
         * 之前声明的 VLA）。 */
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end;
        CG.LOOPCONT[CG.NLOOP]=(CG.NLOOP>0)?CG.LOOPCONT[CG.NLOOP-1]:NULL;
        CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        /* 建 case 值→标签 映射 */
        int ncase=0; char*deflbl=0;
        for(int i=0;i<n->lx->nitems;i++){
            if(n->lx->items[i]->k==N_CASE) ncase++;
            else if(n->lx->items[i]->k==N_DEFAULT) deflbl=newlbl("swdef");
        }
        char**clbl=malloc(sizeof(char*)*(size_t)(ncase?ncase:1));
        { int k=0;
          for(int i=0;i<n->lx->nitems;i++) if(n->lx->items[i]->k==N_CASE)
              clbl[k++]=newlbl("case"); }
        /* 分发 */
        int k=0;
        for(int i=0;i<n->lx->nitems;i++){
            if(n->lx->items[i]->k==N_CASE){
                int t2=tacq();
                /* case 常量按 45-trit 全精度物化：ADDI 直发会把 2^31 截成
                 * 负数（IMM7 overflow），2^63..2^64 截成 0/-1 → 永不匹配。
                 * 与 N_NUM 同走 load_imm128，禁止 (int) 窄化。 */
                load_imm128(t2, n->lx->items[i]->numw);
                emit_rr("SUB", t2, cv, t2);
                emit_branch("BEQ", t2, ZERO, clbl[k]);
                CG.TDN=cbase;          /* 比较用临时回收；cv 不被后续 case 覆写 */
                k++;
            }
        }
        emit_jal(ZERO, deflbl?deflbl:end);
        CG.TDN=0;                      /* 分发结束，case 体各自从零水位生成 */
        /* 体：N_CASE 输出对应标签，N_DEFAULT 输出 default 标签 */
        k=0;
        for(int i=0;i<n->lx->nitems;i++){
            Node*it=n->lx->items[i];
            if(it->k==N_CASE){ lbl(clbl[k]); k++; }
            else if(it->k==N_DEFAULT){ lbl(deflbl); }
            else gen_stmt(it);
        }
        lbl(end);
        CG.NLOOP--;
        CG.CUR_SCOPE=save;
        break;
    }
    case N_DECL:
        for(int i=0;i<n->dx->ndecls;i++){
            LocVar*v=findloc(n->dx->dnames[i]); if(!v) continue;
            if(v->is_vla){ gen_vla_decl(n,i,v); continue; }
            if(!n->dx->dinit[i]) continue;
            /* DEF-DIAG-STRLEAF-01：局部声明的串初始化有三条落位路径——标量走 eval(:10509)、
             * char 数组走逐字符拷贝(:10486)、列表走 gen_init_at(:10466)。后两条里 gen_init_at 已
             * 带判据，前两条绕过了它。这里在分派前统一过一次同一份判据，覆盖全部路径（不新增
             * gen_init_at 调用方，锁 L12 不动）；合法形态（串→指针、char 数组未超长）不报。 */
            if(n->dx->dinit[i]->k==N_STR&&init_str_check(v->adt,n->dx->dinit[i])) continue;
            if(n->dx->dinit[i]->k==N_INITLIST){
                if(v->spilled){
                    /* C §6.7.9：初始化式未列出的元素=0（审计实证：不清零会
                     * 读到上一栈帧残留；现有用例恰在 main 首帧+内存初始全零
                     * 而侥幸全绿）。整块清零后再按列表填。 */
                    int sz=(int)type_size(v->adt);   /* C2-c：语义尺寸（v->adt 按构造恒有） */
                    for(int zb=0; zb<sz; zb++)
                        store_off(0, 8, v->off+zb, slot_char_t());
                    int slot=0;
                    int cx_save=CG.IN_CX_INIT;
                    if(type_is_complex_t(v->adt)) CG.IN_CX_INIT=1;   /* U3：复数载体 re/im 是整数载荷 */
                    gen_init_at(v->adt, v->off, n->dx->dinit[i], &slot);   /* C2-e1 */
                    CG.IN_CX_INIT=cx_save;
                }
                else {                                   /* 标量 {x}：取第一个元素 */
                    Node*first=n->dx->dinit[i];
                    while(first&&first->k==N_INITLIST&&first->lx->nitems>0) first=first->lx->items[0];
                    CG.TDN=0; int r=eval(first);
                    if(v->reg!=r) emit_ri("ADDI", v->reg, r, 0);
                    CG.TDN=0;
                }
                continue;
            }
            if(!v->spilled&&n->dx->dinit[i]->k==N_NUM){
                Node*ini=n->dx->dinit[i];
                Type*ivt=expr_type_adt(ini);
                int ivf=ivt?type_is_float_t(ivt):0;
                int vtf=v->adt?type_is_float_t(v->adt):0;
                if(ivf!=vtf){   /* U3：整浮字面量初始化须经 FCVT，不能直接装入 */
                    int d0=CG.TDN; int tmp=tacq();
                    load_imm128(tmp,ini->numw);
                    int cv;
                    /* DEF-F2BOOL-CAST-01：_Bool ← 浮点字面量按真值，不先截断 */
                    if(ivf&&v->adt&&type_kind(v->adt)==TY_BOOL&&!expr_has_cx_part(ini))
                        cv=emit_ftruth(tmp,d0);
                    else cv=emit_fcvt_raw(tmp,vtf?1:0,d0);   /* i2f / f2i */
                    if(cv!=v->reg) emit_ri("ADDI",v->reg,cv,0);
                } else {
                    load_imm128(v->reg,ini->numw);
                }
                CG.TDN=0; continue;
            }
            /* char 数组字符串初始化（审计 2026-11-24 破案：原 SW 整字存的是
             * 字符串【地址】——`char m[3]="AB"` 得 200 幻影期望值，且
             * 9-tryte 整字越界写相邻局部变量）。C 语义=逐字符拷入：
             * LB 源串逐字节 → SB 落槽；≥N 截断（C 允许无 NUL 形态） */
            {   int isc=0;
            if(v->adt&&type_kind(v->adt)==TY_ARRAY){ isc=is_char_t(type_base(v->adt)); }   /* C3：语义 char 判定 */  /* C2-b */
            if(isc&&n->dx->dinit[i]->k==N_STR){
                Node*st=n->dx->dinit[i];
                int sa=tacq();                      /* 全程驻留：sa 与 ch 必须不同
                 * 寄存器（TDN 过早归零会让 LB 自毁源地址——首字节 65 后续 0 实证） */
                { char sb[64]; snprintf(sb,sizeof(sb),"__strocc_%d",st->strsym); emit_ri_sym("ADDI", sa, ZERO, sb); }
                int ncopy=st->slen;
                {
                  int cap=(int)type_array_len(v->adt); if(cap<0) cap=0;   /* M3-3b B3-b：语义首维 */
                  if(ncopy>cap) ncopy=cap;          /* 无 NUL 形态（C 标准 §6.7.9） */
                }
                for(int b2=0;b2<ncopy;b2++){
                    int ch=tacq();
                    emit_ldst("LB", ch, b2, sa);
                    store_off(ch, 8, v->off+b2, slot_char_t());
                }
                CG.TDN=0;
                /* 其余元素补 NUL（仅当数组比串长——C 要求尾部零填充） */
                { int cap=(int)type_array_len(v->adt); if(cap<0) cap=0;
                  for(int b2=ncopy;b2<cap;b2++)
                      store_off(0, 8, v->off+b2, slot_char_t());
                }
                continue;
            } }
            CG.TDN=0; int r=eval(n->dx->dinit[i]);
            /* U3：通用初始化路径的整浮转换（double d=i / int a=d）。
             * 前两条快路径（N_INITLIST / N_NUM）已各自处理，这里是第三条。 */
            {
                Type*ivt=expr_type_adt(n->dx->dinit[i]);
                int ivf=ivt?type_is_float_t(ivt):0;
                int vtf=v->adt?type_is_float_t(v->adt):0;
                if(ivf!=vtf && !type_is_complex_t(v->adt) && !CG.IN_CX_INIT
                   && !(v->adt&&(type_kind(v->adt)==TY_PTR||type_kind(v->adt)==TY_ARRAY))
                   && !expr_has_cx_part(n->dx->dinit[i])){
                    int d0=CG.TDN;
                    /* DEF-F2BOOL-CAST-01：_Bool 目标 ← 浮点表达式按真值（FEQ） */
                    if(ivf&&v->adt&&type_kind(v->adt)==TY_BOOL)
                        r=emit_ftruth(r,d0);
                    else
                        r=emit_fcvt_raw(r,vtf?1:0,d0);
                }
            }
            if(v->spilled){
                if(struct_of(v->adt)){          /* struct 初始化 = 从源地址整块拷入 */
                    int dst=tacq();
                    addr_add_off(dst, 8, v->off);
                    copy_words(dst,r,(long long)type_size(v->adt));   /* C2-c */
                } else store_off(r,8,v->off,v->adt);
            }
            else if(v->reg!=r) emit_ri("ADDI", v->reg, r, 0);
            CG.TDN=0;
        }
        break;
    case N_EXPR: CG.TDN=0;
        for(Node*s=n->expr; s; s=s->els){ CG.TDN=0; eval(s); }
        CG.TDN=0; break;
    case N_IF: {
        if(!n->els){ char*end=newlbl("endif");
            gen_brfalse(n->cond,end); gen_stmt(n->then); lbl(end);
        } else { char*els=newlbl("else"),*end=newlbl("endif");
            gen_brfalse(n->cond,els);
            gen_stmt(n->then); emit_jal(ZERO, end);
            lbl(els); gen_stmt(n->els); lbl(end);
        }
        break;
    }
    case N_WHILE: {
        char*start=newlbl("while"),*end=newlbl("end");
        lbl(start); gen_brfalse(n->cond,end);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=start; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        gen_stmt(n->stmt); CG.NLOOP--;
        emit_jal(ZERO, start); lbl(end); break;
    }
    case N_DOWHILE: {
        /* do body while(cond); —— 体先执行，条件放尾部判断。
         * continue 跳到条件判断处（cont 标签）。 */
        char*start=newlbl("do"),*cont=newlbl("cont"),*end=newlbl("end");
        lbl(start);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        gen_stmt(n->stmt); CG.NLOOP--;
        lbl(cont);
        gen_brtrue(n->cond,start);
        lbl(end); break;
    }
    case N_FOR: {
        int save=CG.CUR_SCOPE;
        if(n->scope) CG.CUR_SCOPE=n->scope;   /* for-init 声明的作用域覆盖 init/cond/step/body */
        CG.TDN=0;
        if(n->init){
            if(n->init->k==N_DECL) gen_stmt(n->init);
            else for(Node*s=n->init; s; s=s->els){ CG.TDN=0; eval(s); }
        }
        CG.TDN=0;
        char*start=newlbl("for"),*cont=newlbl("cont"),*end=newlbl("end");
        lbl(start);
        if(n->cond) gen_brfalse(n->cond,end);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        gen_stmt(n->stmt); lbl(cont);
        if(n->step){
            /* 逗号 step 链：沿 els 逐个求值（值丢弃） */
            for(Node*s=n->step; s; s=s->els){ CG.TDN=0; eval(s); CG.TDN=0; }
        }
        CG.NLOOP--;
        emit_jal(ZERO, start); lbl(end);
        CG.CUR_SCOPE=save;
        break;
    }
    case N_RETURN:
        CG.TDN=0;
        if(CG.FUNC_SRET && n->expr){
            /* 返回 struct：把值拷进调用方给的缓冲，再把缓冲地址带回去。
             * struct 类型表达式求值 = 首地址，直接 addr_of 即可覆盖变量/成员/调用三种形态。 */
            int dst=tacq();
            load_off(dst, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t());
            if(n->expr->k==N_BIN && (!strcmp(n->expr->s,"+")||!strcmp(n->expr->s,"-"))
               && type_is_complex_t(expr_type_adt(n->expr->l))
               && type_is_complex_t(expr_type_adt(n->expr->r))){
                complex_bin_into(dst,n->expr);
            } else {
                int src=addr_of(n->expr);
                copy_words(dst,src,CG.FUNC_RET_BYTES);
            }
            emit_ri("ADDI", 10, dst, 0);
            CG.TDN=0;
        } else if(n->expr&&n->expr->k==N_CALL
                  && strcmp(n->expr->s,"__builtin_tri_lit")!=0
                  && !ret_conv_needed(n->expr)
                  && !ret_narrow_needed()){    /* return f(...)：结果直接留在 a0。
                       __builtin_tri_lit 结果在临时寄存器（gen 期直发，非 a0 ABI），
                       走下方通用拷贝路径——结构性误判实证：return 直返 0。
                       B4-e：返回类型与调用返回类型浮点性不同（int f() 由 double 函数
                       return）时必须走通用路径接 FCVT，不能直留 a0。 */
            /* 返回类型是 _Bool：结果不能直接留在 a0——取通用拷贝路径做归一 */
            CG.A0_DIRECT=!CG.FUNC_RET_BOOL; eval(n->expr); CG.A0_DIRECT=0;
        } else if(n->expr){ int r=eval(n->expr);
            /* B4-e：返回值整浮转换（C 6.8.6.4 的赋值转换）——返回类型与表达式
             * 浮点性不同且都是标量时发射 FCVT；_Bool 目标走下方真值路径，
             * _BitInt 目标在整数化之后按位宽回绕。 */
            if(ret_conv_needed(n->expr))
                r=emit_fcvt_raw(r,type_is_float_t(CG.FUNC_RET_ADT),CG.TDN);
            /* 返回类型是 _BitInt(N)：`return 9;`（_BitInt(4)）交给调用方的必须是 −7 */
            if(CG.FUNC_RET_BITW) bitint_canon(r,CG.FUNC_RET_BITW,CG.FUNC_RET_BITS);
            /* DEF-CAST-NARROW-RET-01：窄返回类型按目标语义归一（char / __tbool 落 0..242） */
            if(ret_narrow_needed()){
                int rk=type_kind(CG.FUNC_RET_ADT);
                if(rk==TY_CHAR||rk==TY_TBOOL) mod_floor_imm(r,243);
            }
            /* DEF-F2BOOL-CAST-01：返回 _Bool 且表达式是浮点标量 → 真值（FEQ），不先截断 */
            if(CG.FUNC_RET_BOOL&&n->expr){
                Type*rte=expr_type_adt(n->expr);
                if(rte&&type_is_float_t(rte)&&!expr_has_cx_part(n->expr))
                    r=emit_ftruth(r,CG.TDN);
            }
            /* 返回类型是 _Bool：`return 5;` 交给调用方的必须是 1（转换在被调方做） */
            if(CG.FUNC_RET_BOOL) r=bool_canon_value(type_basic(CX.types,TY_BOOL),r);
            if(r!=10) emit_ri("ADDI", 10, r, 0); }
        else emit_ri("ADDI", 10, ZERO, 0);
        CG.TDN=0;
        if(CG.FUNC_EPILOGUE) emit_jal(ZERO, CG.FUNC_EPILOGUE);
        else emit_jalr0(ZERO,RA);
        break;
    case N_BREAK: case N_CONT: {
        int isbr=(n->k==N_BREAK);
        /* break：循环或 switch 内；continue：须在循环内（switch 层继承的外层目标非空） */
        if(isbr){ if(CG.NLOOP<=0){ fprintf(stderr,"break outside loop\n"); exit(1); } }
        else if(CG.NLOOP<=0||!CG.LOOPCONT[CG.NLOOP-1]){ fprintf(stderr,"continue outside loop\n"); exit(1); }
        for(int i=CG.NBLK-1;i>=CG.LOOPBLK[CG.NLOOP-1];i--)
            if(CG.BLKMARK[i]){ LocVar*m=CG.BLKMARK[i]; int r=tacq();
                load_off(r,8,m->off,slot_int_t()); emit_ri("ADDI", SP, r, 0); CG.TDN=0; break; }
        emit_jal(ZERO, isbr?CG.LOOPEND[CG.NLOOP-1]:CG.LOOPCONT[CG.NLOOP-1]);
        break;
    }
    default: break;
    }
}

static void collect_decls(Node*n,int scope){
    if(!n) return;
    switch(n->k){
    case N_DECL:
        for(int i=0;i<n->dx->ndecls;i++){
            /* 严格 C：同一作用域内重声明非法，诚实拒绝；父链同名是合法遮蔽，
             * 分配独立槽/类型。cpp 前端已根修为生成合法的 try 块/RAII 前导。 */
            if(findloc_exact(n->dx->dnames[i],scope)){
                fprintf(stderr,"redeclaration of '%s' in same scope\n",n->dx->dnames[i]);
                exit(1);
            }
            int vi=CG.NLOC;                       /* v 在 LOC 的下标：跨 loc_new 后按此重取 */
            LocVar*v=loc_new(); v->name=n->dx->dnames[i]; v->ty=n->dx->dtypes[i];
            v->adt=n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL; v->scope=scope;
            if(n->dx->dvla_ndims&&n->dx->dvla_ndims[i]>0){
                char eb[256]; snprintf(eb,sizeof(eb),"%s",v->ty);
                int el=strlen(eb); if(el>0&&eb[el-1]=='*') eb[--el]=0;
                /* v->adt 是声明处按构造给出的（parse_vla_decl：各维都是运行期维度），这里直接用 */
                v->is_vla=1; v->vla_ndims=n->dx->dvla_ndims[i];
                { Type*ebt=v->adt; while(ebt&&type_kind(ebt)==TY_ARRAY) ebt=type_base(ebt);   /* C3：解包全部数组层取基元素宽度（v->ty 存基类型串，旧口径同） */
                  v->vla_elem=ebt?(int)type_size(ebt):9; }
                v->spilled=1;
                /* 标记槽按函数内 scope 号索引、定长 256：此前 scope≥256 静默不建
                 * 标记 → 块退出不回收 VLA 栈（循环内=栈无界增长）→ 诚实拒绝 */
                if(scope>=256){ fprintf(stderr,
                    "VLA in function with too many scopes (>%d)\n",255); exit(1); }
                if(scope>=0&&CG.VLA_MARK[scope]<0){
                    LocVar*m=loc_new(); m->name="__vla_mark"; m->ty="int*"; m->adt=type_ptr(CX.types,slot_int_t(),0);
                    m->spilled=1; m->scope=scope; CG.VLA_MARK[scope]=CG.NLOC-1;
                }
                v=&CG.LOC[vi];                    /* 上面的 loc_new 可能已扩容 LOC */
            }
            if(getenv("TRV_TYPE_ASSERT") && v->adt && !v->is_vla
               && (int)type_size(v->adt)!=ty_bytes(v->ty)){ /* TRV-TY-EXEMPT: type-assert 调试期跨源对账（B8 复核 NDEBUG 编译掉） C4 */
                fprintf(stderr,"TYPE MISMATCH local '%s' ty=%s adt=%u\n",
                        v->name,v->ty,type_size(v->adt));
                exit(3);
            }
            if(n->dx->dgnames&&n->dx->dgnames[i]){
                /* 0.1.20：局部 static 已提升为唯一 BSS 全局；名字解析仍按
                 * 块作用域可见，存取走全局地址，不占帧槽/寄存器。 */
                v->is_static=1;
                v->g=global_find(n->dx->dgnames[i]);
                if(!v->g){
                    fprintf(stderr,"internal: hoisted static '%s' missing global '%s'\n",
                            n->dx->dnames[i],n->dx->dgnames[i]);
                    exit(2);
                }
                continue;
            }
            int isarr=(v->adt&&type_kind(v->adt)==TY_ARRAY);   /* C2-f：语义版 */
            /* 1-tryte 整数必须落栈：赋值要按 tryte 截断（SB mod 243），读取要按符号性
             * 扩展（LB/LBU）。放在寄存器里就没有这个归一化点，signed char c=200
             * 会原样返回 200 而不是 -43。 */
            v->spilled = v->is_vla || isarr || struct_of(v->adt)!=NULL
                       || (v->adt&&type_kind(v->adt)==TY_BITINT)          /* _BitInt：存取即回绕，必须经类型化存取 */
                       || is_va_list_t(v->adt) || is_char_t(v->adt) || (v->adt&&type_kind(v->adt)==TY_BOOL)   /* C2-d */
                       || type_is_volatile(v->adt);   /* volatile 对象每次访问都落内存槽 */
        }
        /* 初始化式里可能取址/调用，需要继续扫描（&x 必须把 x 赶到栈上） */
        for(int i=0;i<n->dx->ndecls;i++) collect_decls(n->dx->dinit[i],scope);
        if(n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
            for(int d=0;d<n->dx->dvla_ndims[i];d++)
                collect_decls(n->dx->dvla_dims[i][d],scope);
        break;
    case N_BLOCK: {
        int s=scope_new(scope); n->scope=s;
        for(int i=0;i<n->lx->nitems;i++) collect_decls(n->lx->items[i],s);
        break;
    }
    case N_IF: collect_decls(n->cond,scope);collect_decls(n->then,scope);collect_decls(n->els,scope); break;
    case N_WHILE: collect_decls(n->cond,scope);collect_decls(n->stmt,scope); break;
    case N_DOWHILE: collect_decls(n->cond,scope);collect_decls(n->stmt,scope); break;
    case N_FOR: {
        /* C99：for-init 声明的 i 属于 for 自己的作用域，循环体是子作用域 */
        int s=scope_new(scope); n->scope=s;
        collect_decls(n->init,s);collect_decls(n->cond,s);
        collect_decls(n->step,s);collect_decls(n->stmt,s);
        break;
    }
    case N_EXPR: collect_decls(n->expr,scope); break;
    case N_RETURN: collect_decls(n->expr,scope); break;
    /* 取址的局部变量必须落栈：寄存器里的变量没有地址 */
    case N_ADDR:
        if(n->e&&n->e->k==N_VAR){ LocVar*v=findloc_at(n->e->s,scope); if(v) v->spilled=1; }
        collect_decls(n->e,scope);
        break;
    case N_ASSIGN:
        collect_decls(n->l,scope); collect_decls(n->r,scope);
        /* 复合赋值 × 非平凡左值（Bin 左操作数与赋值目标共享节点）：按语句站点
         * 分配"地址暂存槽"（帧内 9 tryte），供 eval N_ASSIGN 保证地址只求一次；
         * 嵌套/递归各站点各一份。名字取函数内 NLOC 保证唯一（名字区每函数重置）；
         * strsym 存 1 基 LOC 下标（0=无槽；该字段此前仅 N_STR 使用）。 */
        if(!n->strsym&&n->r&&n->r->k==N_BIN&&n->r->l==n->l&&n->l->k!=N_VAR){
            if(CG.CMPD_USED+32>CMPD_ARENA_BYTES){
                fprintf(stderr,"too many compound-assignment sites in one function (>%d)\n",
                        CMPD_MAX_SITES); exit(1); }
            char*nm=CG.CMPD_ARENA+CG.CMPD_USED;
            CG.CMPD_USED+=1+snprintf(nm,32,"__cmpd_%d",CG.NLOC);
            LocVar*h=loc_new(); h->name=nm; h->ty="int*"; h->adt=type_ptr(CX.types,slot_int_t(),0); h->spilled=1; h->scope=scope;
            n->strsym=CG.NLOC;
        }
        break;
    case N_BIN: collect_decls(n->l,scope); collect_decls(n->r,scope); break;
    case N_UN: collect_decls(n->e,scope); break;
    case N_PREINC: collect_decls(n->e,scope); break;
    case N_SWITCH: {
        /* switch 体一个作用域（case 标签不另开）；控制表达式在外层求值 */
        int s=scope_new(scope); n->scope=s;
        collect_decls(n->cond,scope);
        for(int i=0;i<n->lx->nitems;i++) collect_decls(n->lx->items[i],s);
        break;
    }
    case N_POSTINC: collect_decls(n->e,scope); break;
    case N_DEREF: collect_decls(n->e,scope); break;
    case N_CAST: collect_decls(n->e,scope); break;   /* *(int*)&x：取址藏在 cast 里，漏扫则 x 留寄存器 → 取址 UNSUPPORTED */
    /* 花括号里同样可能取址/调用：初始化列表 { &x }、复合字面量 (T){…}。此前落 default
       不扫 → x 留在寄存器 → "address of register-allocated local"（2026-12-05）。 */
    case N_COMPOUND: collect_decls(n->e,scope); break;
    case N_INITLIST: for(int i=0;i<n->lx->nitems;i++) collect_decls(n->lx->items[i],scope); break;
    case N_INDEX: collect_decls(n->l,scope); collect_decls(n->r,scope); break;
    case N_MEMBER: collect_decls(n->l,scope); break;
    case N_SIZEOF: if(n->e) collect_decls(n->e,scope); break;
    case N_CALL: for(int i=0;i<n->cx->nargs;i++) collect_decls(n->cx->args[i],scope); break;
    case N_VASTART: case N_VAARG: case N_VAEND: collect_decls(n->e,scope); break;
    default: break;
    }
}

/* 判断表达式/语句里是否含"真实函数调用"（非 syscall）。syscall 用 ECALL 不改 ra。 */
static int is_syscall_name(const char*s){
    /* 坑实录：与 syscall_no 是双点白名单（scan_undef/表驱动各一份），
       新增 syscall 名必须两处同步——coreid/msend/mrecv 曾漏此处致
       undefined reference（2026-11-23 T11 AMP）。 */
    static const char*sys[]={"write","read","read8","write8","exit","brk","getcwd","openat","close",
        "lseek","readv","writev","newfstatat","fstat","exit_group","set_tid_address",
        "futex","clock_gettime","sched_yield","rt_sigaction","rt_sigprocmask",
        "rt_sigreturn","uname","getpid","gettid","munmap","mmap","mprotect","getrandom",
        "coreid","msend","mrecv","mrecvw","mipi","unlink","rename",NULL};
    for(int i=0;sys[i];i++) if(!strcmp(s,sys[i])) return 1;
    return 0;
}
static int max_args(Node*n){
    if(!n) return 0;
    int m=0;
    if(n->k==N_CALL&&n->cx->nargs>m) m=n->cx->nargs;
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++){ int v=max_args(all[i]); if(v>m) m=v; }
    if(n->lx) for(int i=0;i<n->lx->nitems;i++){ int v=max_args(n->lx->items[i]); if(v>m) m=v; }
    if(n->cx) for(int i=0;i<n->cx->nargs;i++){ int v=max_args(n->cx->args[i]); if(v>m) m=v; }
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++){ int v=max_args(n->dx->dinit[i]); if(v>m) m=v; }
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++){ int v=max_args(n->dx->dvla_dims[i][d]); if(v>m) m=v; }
    return m;
}
static int has_any_call(Node*n){
    if(!n) return 0;
    if(n->k==N_CALL) return 1;                 /* 含 syscall：ECALL 同样吃 a0-a7 */
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(has_any_call(all[i])) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(has_any_call(n->lx->items[i])) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(has_any_call(n->cx->args[i])) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(has_any_call(n->dx->dinit[i])) return 1;
/* 局部 VLA 维度表达式（2026-12-05）：此前各预遍历都不走 dvla_dims——
       维度里的调用让函数被当成叶子：ra 不存、形参留在 a 系被调用冲掉
       （`int v[n + f(1)]` 实测 n 变成 f 的返回值，HEAD 即错）。 */
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(has_any_call(n->dx->dvla_dims[i][d])) return 1;
    return 0;
}
static int has_call(Node*n){
    if(!n) return 0;
    if(n->k==N_CALL){
        if(!is_syscall_name(n->s)) return 1;
        /* 0.1.16：syscall 本身不 clobber ra，但实参里的普通调用会——
         * fseek 的 lseek(fd_of(f),…) 曾因此漏存 ra（返回跳回函数中部死循环）。 */
        if(n->e && has_call(n->e)) return 1;
        for(int i=0;i<n->cx->nargs;i++) if(has_call(n->cx->args[i])) return 1;
        return 0;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(has_call(all[i])) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(has_call(n->lx->items[i])) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(has_call(n->cx->args[i])) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(has_call(n->dx->dinit[i])) return 1;
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(has_call(n->dx->dvla_dims[i][d])) return 1;
    return 0;
}
static long TRV_HIR_FN_TOTAL=0, TRV_HIR_FN_IR=0;   /* X1 预检：本 TU 的函数覆盖统计 */

/* ---- M3-06c：双轨的形状组（F2-a）----
 * IR 路径接「函数体是一条 `return <整型表达式>;`」且返回类型为 int 的函数。
 * 表达式收：非负整数字面量；一元 - ! ~；二元 + - * / % 与 < <= > >= == !=。
 * `*` 的一个操作数是字面量、另一个不是时旧 eval_bin 会走乘法强度削减——本组不复制
 * 那条捷径，遇到即回退；比较的发射直接调用 emit_rel_u，与旧路径共用同一张表。
 * 发射逐步镜像旧 eval / eval_leaf / eval_bin 的整数路径；谓词外的函数走旧路径。 */
/* RFC-M4-04 boundary: C AST 字面量准入：读 NodeKind/TK 字面量形状；准入层判据，不进 HIR 发射。 */
static int hir_leaf_ok(Node *n){
    if(!n||n->k!=N_NUM) return 0;
    /* S18：浮点字面量（词法层挂 TRV_FLT_MARK，numw 是 TF45 raw）目标类型为浮点时准入；
     * 不经过宿主 double/host 转换，raw 由 hr_lower 原样进 H_CONST。 */
    if(n->s&&!strcmp(n->s,TRV_FLT_MARK))
        return ast_node_ty(n)&&type_is_float_t(ast_node_ty(n))&&!type_is_complex_t(ast_node_ty(n));
    /* DEF-HIR-LEAFOK-01（② 后续微批，2026-12-18）：撤负常量与 >2^63-1 两道回避闸——
     * hr_word_of/hr_wide_of（DEF-HIR-NEGCASE-01）后发射器对任意 tri_wide 常量两轨同形
     * （枚举负常量、超 64 位常量的红锁在 hir_dual：enum_neg_*、huge_const_ret）。 */
    return 1;
}

/* F3-a 第五片：指针标量。本目标上指针与 int 同宽（都是 1 个字）：旧路径按字搬运局部与形参
 * （eval_leaf 的 N_VAR——常驻寄存器直返、落栈则 load_off；load_mem 对 TY_PTR 与 TY_INT 同走 LW），
 * 所以 IR 侧把 TY_PTR 与 int 一样当「字标量」放行。
 * 指针算术不在本片：旧路径按元素大小缩放（eval_bin 的 lptr/rptr 分支发射 MUL/DIV），
 * IR 的 H_BIN 只做 ADD/SUB——谓词显式拒绝指针/数组操作数，避免静默错编
 * （全局指针参与 `+` 在本片之前就会走 IR 并静默少乘元素大小）。
 * W2.2-S1（2026-12-21）：int 之外的 9-tryte 整型同样按字标量放行——本目标上 short / unsigned short /
 * unsigned / long / unsigned long / long long / unsigned long long 与 int 同宽同值域（type_basic：
 * 除 char 系 / _Bool 外一律 size 9），旧路径按字搬运局部与形参，排除它们是判据口径而不是数据模型
 * （W2.1 盘点：含这一类拒绝点的回退函数 800 个、只卡它的 480 个）。符号性不归这里管：发射器按
 * 操作数类型选 DIVU / REMU / SLTU（镜像 eval_bin 的 uns 规则）；条件位的无符号比较仍由
 * hir_cond_tree_ok 拒（S2 的片）。char 系（1 tryte，LB/SB 窄化）与 _Bool 不在此列。
 * 红锁 tests/hir_word_scalar.py（9 种类型 × 17 形态，宿主 / 模式 0 / IR 三列）。 */
static int hir_lint_t(Type *t){               /* int 之外的 9-tryte 整型 */
    if(!t) return 0;
    switch(type_kind(t)){
    case TY_SHORT: case TY_USHORT: case TY_UINT: case TY_LONG: case TY_ULONG:
    case TY_LLONG: case TY_ULLONG: case TY_ENUM:
        return 1;
    default:
        return 0;
    }
}
static int hir_scalar_word(Type *t){          /* 字标量：int、其余 9-tryte 整型、指针、char 系、_Bool、浮点 */
    if(!t) return 0;
    if(hir_lint_t(t)) return 1;
    if(type_is_float_t(t)) return 1;          /* S18：float/double/ldouble 同一 9-tryte TF45 raw 载体 */
    switch(type_kind(t)){
    case TY_INT: case TY_PTR:
    case TY_CHAR: case TY_SCHAR: case TY_UCHAR:
    case TY_BOOL:
        return 1;
    default:
        return 0;
    }
}
/* W2.2-S8：数组型值/元素的口径——字标量，或元素本身是数组（二维及以上的下标与退化）。
 * 值语境的数组/数组元素 = 首地址（旧路径 eval_r 对 struct/union/array 一律给 pa；数组值按
 * 退化为 ptr(元素) 参与指针算术）。取址语境另收 struct/union 元素（hir_index_addr_ok）。 */
static int hir_arr_val_ok(Type *t){
    if(!t) return 0;
    return hir_scalar_word(t)||(type_kind(t)==TY_ARRAY&&type_base(t)!=NULL);
}
static int hir_ptr_arith(Type *t){             /* 参与算术要缩放的形态：指针与数组 */
    if(!t) return 0;
    return type_kind(t)==TY_PTR||type_kind(t)==TY_ARRAY;
}
static int hirl_is_rec(Type *adt);
/* RFC-M4-04 boundary:前置原型（C AST 表达式准入） */
static int hir_expr_tree(Node *n);   /* 前置：hir_call_fast_ok 的一般实参形态用 */
/* RFC-M4-04 boundary:前置原型（C AST 值位置 ++/-- 准入） */
static int hir_incdec_val_ok(Node *n);   /* 前置：hir_expr_tree 的 RFC-M4-03 值位置 ++/-- 用 */
/* RFC-M4-04 boundary:前置原型（C AST 值位置复合赋值准入） */
static int hir_compound_val_ok(Node *n);   /* 前置：hir_expr_tree 的 test66 值位置复合赋值用 */
/* W2.2-S4：变参调用的两个查表（准入 hir_call_fast_ok 与降低 hr_lower 的 N_CALL 同用，两边口径一致）。
 * fn_fixed_nparams：定参个数——本单元定义 / 导入的函数（FNS）优先，其次原型登记表（PROTOS）；都没有 = -1。
 *   与 fn_is_variadic 的查表同层（FNEYS 是 FNS 的派生表，不必再查）。
 * hir_call_arg_adt：第 i 个实参的落位类型。定参位置沿用 call_param_adt；变参位置没有形参类型
 *   （call_param_adt 对定参之外返回空——只去掉变参拒绝时，准入循环对每个带变参实参的调用都回退在
 *   「pa 为空」上），改取实参自身类型经缺省实参提升（char / short / _Bool / 枚举 → int，数组名退化为
 *   指针；cond_arm_type）。只对已知的变参被调方给；无原型调用仍返回空（不放宽）。
 * 浮点实参不在本片（FLOAT 类仍在准入层回退）；间接调用（函数指针）指向变参函数的也不在本片。
 * 红锁 tests/hir_variadic_call.py（变参调用在调用函数里的 24 种出现位置，宿主 / 模式 0 / IR 三列）。 */
static int fn_fixed_nparams(const char*name){
    int k;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) return symfn_nparams(k);
    for(k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name)) return SYM.PROTNP[k];
    return -1;
}
/* RFC-M4-04 boundary: C AST 调用实参类型推导：需 N_CALL 子树与形参表；边界类型判定，不进发射器。 */
static Type *hir_call_arg_adt(Node *n,int i){
    Type *pa=call_param_adt(n,i), *at;
    int nfx;
    if(pa) return pa;
    if(!fn_is_variadic(n->s)) return NULL;
    nfx=fn_fixed_nparams(n->s);
    if(nfx<0||i<nfx) return NULL;
    at=ast_node_ty(n->cx->args[i]);
    if(!at) return NULL;
    if(type_kind(at)==TY_ARRAY) at=type_ptr(CX.types,type_base(at),0);
    return cond_arm_type(at);
}
/* W2.2-S10：裸名调用的函数指针变量判据（镜像 eval_call 的 via_var：本单元已定义函数名的直调优先；
 * 否则局部/全局指针变量作被调对象，走 JLE 的间接通道）。 */
static int hir_fn_defined(const char*name){
    int k;
    for(k=0;k<SYM.NFN;k++)
        if(symfn_name(k)&&!strcmp(symfn_name(k),name)) return 1;
    return 0;
}
static int hir_via_var_ok(const char*name){
    LocVar *v;
    Global *g;
    if(hir_fn_defined(name)) return 1;
    v=findloc(name);
    if(v) return v->adt&&type_kind(v->adt)==TY_PTR&&!v->is_vla&&(!v->is_static||v->g!=NULL);
    g=global_find(name);
    return g&&g->adt&&type_kind(g->adt)==TY_PTR;
}
static int call_arity_bad_fast(const char*name,int nargs){
    int k, np=0, var=0;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) break;
    if(k<SYM.NFN){ np=symfn_nparams(k); var=symfn_variadic(k); }
    else if(findloc(name)||global_find(name)) return 0;
    else if(!fn_proto_sig(name,&np,&var)) return 0;
    if(np<0||var||!strcmp(name,"main")) return 0;
    return nargs!=np;
}
/* F2-b 第三片：调用只收旧路径「快速实参通道」的形态——直接命名函数（变参被调方自 W2.2-S4 起放行）、
 * 实参不超过寄存器窗口、实参只是非负字面量或 int 标量局部、形参全 int、返回 int。
 * 与 eval_call 的 fast 判据同集但更窄；任何一条不满足都回退旧路径。 */
/* RFC-M4-04 boundary: C AST 调用形态准入：遍历 N_CALL 节点/实参树；准入拒绝未覆盖形态。 */
static int hir_call_fast_ok(Node *n){
    int i, indirect;
    if(!n||n->k!=N_CALL||!n->s||!n->cx) return 0;
    if(!strcmp(n->s,"__builtin_tri_lit")) return 0;
    indirect = (n->s[0]=='(');
    if(indirect){
        /* F3-a-19 SMALL-4：间接调用 (*target)(...)。本片只收签名已知、目标表达式可降级且
         * 目标里不含嵌套调用的形态（目标求值顺序与暂存块由 H_CALL 慢路径逐条镜像）。
         * F3-a-21：目标按 call_target_reg 的解引用跳过规则校验（`(*p)(...)` 的 N_DEREF
         * 被跳过，直接校验 p——N_DEREF 值语境谓词只收字标量）。 */
        Node *tgt=n->e;
        Type *tt;
        if(strcmp(n->s,"(*target)")) return 0;
        if(!tgt||has_any_call(tgt)) return 0;
        tt=ast_node_ty(tgt);
        if(tgt->k==N_DEREF&&!(tt&&type_kind(tt)==TY_PTR)){
            if(!tgt->e||!hir_expr_tree(tgt->e)) return 0;
        } else if(!hir_expr_tree(tgt)) return 0;
    } else {
        if((findloc(n->s)!=NULL||global_find(n->s)!=NULL)&&!hir_via_var_ok(n->s)) return 0;   /* W2.2-S10：函数指针变量裸名调用 */
        /* W2.2-S14：未知的非 syscall 被调方不再拒收——旧路径把无原型/隐式声明按符号直发 JAL
         *（c89 跨单元由链接期解析），HIR 降低同样落到 H_SYM 直调。 */
    }
    if(n->cx->nargs>64
       ||(!indirect&&call_arity_bad_fast(n->s,n->cx->nargs)))
        return 0;   /* W2.2-S10：>8 实参经参数块（上限 64；超限回退）；W2.3：实参个数不符回退旧路径报诊断 */
    /* F3-a 第十一片：void 返回的调用也可走快速通道（语句位置的 g(); 与 return g(); 都走它）。
     * 旧路径 eval_call 对返回类型不做限制，按同一套实参/结果协议发码；返回 void 时结果寄存器
     * 里的值无人消费（语句位置丢弃，或 return g(); 直接留 a0）。
     * W2.2-S14：无原型/隐式声明的 call_ret_adt 为空，旧路径按字标量（缺省 int）发射，准入同口径放行。 */
    { Type *rt=call_ret_adt(n);
      /* 聚合体 ABI 批 B：聚合返回放行（慢路径 + sret 缓冲）。 */
      if(rt&&!(hir_scalar_word(rt)||type_kind(rt)==TY_VOID
                ||type_kind(rt)==TY_STRUCT||type_kind(rt)==TY_UNION)) return 0; }
    for(i=0;i<n->cx->nargs;i++){
        Node *a=n->cx->args[i];
        Type *pa=hir_call_arg_adt(n,i);   /* W2.2-S4：变参位置取实参自身类型经缺省实参提升 */
        /* 聚合形参放行（地址语义进 arg 块）；标量口径不变。
         * W2.2-S14：无形参表（无原型/隐式声明/变参位置以外）时 pa 为空，落位不设类型约束，靠后面的
         * 实参形态分支判定（旧路径同样看不到形参类型，跳过 FCVT 类转换）。 */
        if(pa&&!(hir_scalar_word(pa)||type_kind(pa)==TY_STRUCT||type_kind(pa)==TY_UNION)) return 0;
        if(a&&a->k==N_NUM){ if(!hir_leaf_ok(a)) return 0; continue; }
        if(a&&a->k==N_VAR){
            LocVar *v=findloc(a->s);
            if(v){
                if(v->is_static||v->is_vla||!v->adt) return 0;
                /* F3-a-29 ARRAY-DECAY：数组实参（局部/全局数组名退化为首地址）走慢路径装载。 */
                /* DEF-HIR-ADMIT-EARLYRET-01（2026-12-20）：数组实参合格只是这一项合格，
                 * 后面的实参继续查（此前在这里 return 整个调用的结论，后面的实参没人查）。 */
                if(type_kind(v->adt)==TY_ARRAY){
                    if(!type_base(v->adt)||!(hir_arr_val_ok(type_base(v->adt))
                       ||type_kind(type_base(v->adt))==TY_STRUCT||type_kind(type_base(v->adt))==TY_UNION)) return 0;
                    continue;
                }
                /* 聚合体 ABI 批 C：按值传参的局部聚合体实参——地址语义进 arg 块
                 *（H_CALL 慢路径对聚合槽取址，镜像 legacy eval_call「struct 实参必须
                 * 传地址」12105；cpp_ir_dual 的 test59 钉住）。 */
                if(struct_of(v->adt)&&!type_is_volatile(v->adt)) continue;
                if(!hir_scalar_word(v->adt)||struct_of(v->adt)) return 0;
                continue;
            }
            { Global *g=global_find(a->s);
              if(g&&g->adt&&type_kind(g->adt)==TY_ARRAY
                 &&type_base(g->adt)&&(hir_arr_val_ok(type_base(g->adt))
                   ||type_kind(type_base(g->adt))==TY_STRUCT||type_kind(type_base(g->adt))==TY_UNION)) continue;
              /* F3-a-30 CALL-ARG-GLOBAL：全局标量/指针实参（IR 慢路径求值 → H_LOAD(H_SYM) 镜像 load_glob）。 */
              if(g&&g->adt&&hir_scalar_word(g->adt)&&!type_is_volatile(g->adt)) continue; }
            if(is_known_fn(a->s)) continue;   /* W2.2-S10：函数名作实参（函数指针退化） */
            return 0;
        }
        /* F3-a 第十二片：一般实参表达式（cast / 二元 / 成员读 / &地址…，无调用）。
         * 旧路径的慢路径（arg_stage 暂存块）已由 H_CALL 发射器逐条镜像。 */
        if(a&&hir_expr_tree(a)) continue;
        return 0;
    }
    return 1;
}

static int hir_cmp_op(const char *op){
    if(!strcmp(op,"<")) return H_CMP_LT;
    if(!strcmp(op,"<=")) return H_CMP_LE;
    if(!strcmp(op,">")) return H_CMP_GT;
    if(!strcmp(op,">=")) return H_CMP_GE;
    if(!strcmp(op,"==")) return H_CMP_EQ;
    if(!strcmp(op,"!=")) return H_CMP_NE;
    return -1;
}

static int hir_int_target(Type *t){
    if(!t) return 0;
    switch(type_kind(t)){
    case TY_BOOL: case TY_TBOOL:
    case TY_CHAR: case TY_SCHAR: case TY_UCHAR:
    case TY_SHORT: case TY_USHORT: case TY_INT: case TY_UINT:
    case TY_LONG: case TY_ULONG: case TY_LLONG: case TY_ULLONG:
    case TY_TINT: case TY_TINT2: case TY_ENUM:
        return 1;
    default:
        return 0;
    }
}

/* T0c-2 片 3：多级点号链（h.a.id）的**取址语境**判据——中间层是结构体成员，
 * 值语境的「成员必须字标量」不适用；逐层要求基址可寻址（变量名走 F3-a-32 的
 * 落栈局部/全局结构体口径，成员基址递归）。 */
/* RFC-M4-04 boundary: C AST 成员链准入：N_MEMBER/N_CALL 链形状；留在 AST 边界。 */
static int hir_dot_chain_ok(Node *m){
    Type *bt;
    if(!m) return 0;
    if(m->k==N_CALL){
        Type *ct=ast_node_ty(m);
        return ct&&(type_kind(ct)==TY_STRUCT||type_kind(ct)==TY_UNION)&&hir_call_fast_ok(m);
    }
    if(m->k!=N_MEMBER) return 0;
    if(m->arrow){
        Type *BT=ast_node_ty(m->l);
        TypeStruct *sd;
        int i;
        if(!BT||type_kind(BT)!=TY_PTR) return 0;
        bt=type_base(BT);
        if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)||!type_struct_info(bt)) return 0;
        if(!hir_expr_tree(m->l)) return 0;
        sd=type_struct_info(bt);
        for(i=0;i<sd->nfields;i++)
            if(sd->fields[i].name&&!strcmp(sd->fields[i].name,m->s)) return 1;
        return 0;
    }
    if(m->l->k==N_VAR){
        LocVar *lv=findloc(m->l->s);
        if(lv) return lv->adt&&(type_kind(lv->adt)==TY_STRUCT||type_kind(lv->adt)==TY_UNION)&&lv->spilled;
        { Global *g=global_find(m->l->s);
          return g&&g->adt&&(type_kind(g->adt)==TY_STRUCT||type_kind(g->adt)==TY_UNION); }
    }
    if(m->l->k==N_MEMBER) return hir_dot_chain_ok(m->l);
    return 0;
}

/* W2.2-S6（含 S5）：下标表达式的**取址**判据（&arr[i] 与 arr[i].f 的基址共用）。
 * 与值读的 N_INDEX 判据（hir_expr_tree 内，元素须字标量）不同：取地址允许元素是字标量或聚合体
 * （struct/union）；局部数组须落栈、非 VLA/static；指针基址按值表达式判据。 */
/* RFC-M4-04 boundary: C AST 下标取址准入：读 N_INDEX 元素/基址形状；保留 AST 边界判据。 */
static int hir_index_addr_ok(Node *n){
    Type *bt=ast_node_ty(n->l);
    Type *et=bt?type_base(bt):NULL;
    if(!et) return 0;
    if(!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION
         ||type_kind(et)==TY_ARRAY)) return 0;
    if(!n->r) return 0;
    if(n->r->k==N_NUM){ if(n->numw<0) return 0; }
    else if(!hir_expr_tree(n->r)) return 0;
    if(n->l->k==N_VAR){
        LocVar *lv=findloc(n->l->s);
        if(lv){
            if(lv->adt&&type_kind(lv->adt)==TY_ARRAY){
                Type *el=type_base(lv->adt);
                if(!((lv->spilled&&!lv->is_vla&&!lv->is_static)||(lv->is_static&&lv->g))||!el) return 0;
                return hir_scalar_word(el)||type_kind(el)==TY_STRUCT||type_kind(el)==TY_UNION
                       ||type_kind(el)==TY_ARRAY;
            }
            return hir_expr_tree(n->l);
        }
        { Global *g=global_find(n->l->s);
          if(!g||!g->adt) return 0;
          if(type_kind(g->adt)==TY_ARRAY){
              Type *el=type_base(g->adt);
              if(!el) return 0;
              return hir_scalar_word(el)||type_kind(el)==TY_STRUCT||type_kind(el)==TY_UNION
                     ||type_kind(el)==TY_ARRAY;
          }
          if(type_kind(g->adt)==TY_PTR) return hir_expr_tree(n->l);
          return 0; }
    }
    return hir_expr_tree(n->l);
}
/* RFC-M4-04 boundary: C AST 表达式树准入总入口：需要 NodeKind/子节点遍历；HIR 准入边界，不进发射器。 */
static int hir_expr_tree(Node *n){
    if(!n) return 0;
    if(n->k==N_NUM) return hir_leaf_ok(n);
    if(n->k==N_STR) return n->s!=NULL;   /* W2.2-S3：字符串字面量（符号 __strocc_<strsym>，解析期已登记；降低见 hr_lower） */
    if(n->k==N_PREINC||n->k==N_POSTINC) return hir_incdec_val_ok(n);   /* RFC-M4-03：值位置 ++/--（条件位随之消解） */
    if(n->k==N_ASSIGN) return hir_compound_val_ok(n);   /* test66 小批：值位置复合赋值 */
    if(n->k==N_CALL) return hir_call_fast_ok(n);   /* F3-a-17 CALL-POS：表达式位置的调用 */
    if(n->k==N_CAST){
        /* F3-a-21 TERNARY 顺带根修：只放行发射器真正实现的转换（NONE/EXT/TRUNC/TRUTH）。
         * F3-a-28 PTRINT-CAST：指针↔整数显式强转（H_CONV_PTRINT，同宽搬运——旧路径
         * eval_cast 默认分支 `int v=eval(n->e); return v;`）。F2I/I2F 仍回退。
         * F3-a-29 ARRAY-DECAY：数组源强转（数组名先退化为首地址，指针/整型目标）同样放行。 */
        Type *to=ast_node_ty(n);
        { Type *from=ast_node_ty(n->e);
          if((to&&type_kind(to)==TY_VOID)||(from&&type_kind(from)==TY_ARRAY&&to
             &&(type_kind(to)==TY_PTR||hir_int_target(to))
             &&type_kind(to)!=TY_BOOL&&type_kind(to)!=TY_TBOOL&&type_kind(to)!=TY_CHAR
             &&type_kind(to)!=TY_SCHAR&&type_kind(to)!=TY_UCHAR
             &&type_kind(to)!=TY_BITINT&&type_kind(to)!=TY_TINT2))
              return hir_expr_tree(n->e);
        }
        int ck=hir_conv_classify(ast_node_ty(n->e),to,H_CTX_CAST);
        if(type_is_complex_t(to)||(n->e&&type_is_complex_t(ast_node_ty(n->e)))
           ||(to&&type_kind(to)==TY_TINT2)||(ck!=H_CONV_NONE&&ck!=H_CONV_EXT&&ck!=H_CONV_TRUNC&&ck!=H_CONV_TRUTH
           &&ck!=H_CONV_PTRINT&&ck!=H_CONV_I2F&&ck!=H_CONV_F2I))
            return 0;   /* W2.3：__tint2 3^20 窄化 HIR 未实现，整函数回退 */
        if(to&&type_kind(to)==TY_PTR){
            if(ck==H_CONV_NONE) return hir_expr_tree(n->e);
            if(ck==H_CONV_PTRINT) return hir_int_target(ast_node_ty(n->e))&&hir_expr_tree(n->e);
            return 0;
        }
        if(ck==H_CONV_PTRINT) return type_kind(ast_node_ty(n->e))==TY_PTR
                                     &&hir_int_target(to)&&hir_expr_tree(n->e);
        return (hir_int_target(to)
                ||(to&&type_is_float_t(to)&&(ck==H_CONV_NONE||ck==H_CONV_I2F)))
               &&hir_expr_tree(n->e);
    }
    if(n->k==N_VAR){
        { LocVar *lv=findloc(n->s);
          if(lv){
              /* F3-a-29 ARRAY-DECAY：局部数组名退化为首地址；W2.2-S15：static 局部在 hoist 全局区。 */
              if(lv->adt&&type_kind(lv->adt)==TY_ARRAY)
                  return lv->is_static
                         ? (lv->g&&type_base(lv->adt)&&(hir_arr_val_ok(type_base(lv->adt))
                            ||type_kind(type_base(lv->adt))==TY_STRUCT||type_kind(type_base(lv->adt))==TY_UNION))
                         : (lv->spilled&&!lv->is_vla&&type_base(lv->adt)&&(hir_arr_val_ok(type_base(lv->adt))
                            ||type_kind(type_base(lv->adt))==TY_STRUCT||type_kind(type_base(lv->adt))==TY_UNION));
              return lv->is_static
                     ? (lv->g&&!struct_of(lv->adt)&&hir_scalar_word(lv->adt)&&!type_is_volatile(lv->adt))
                     : (lv->adt&&hir_scalar_word(lv->adt));
          } }
        { Global *g=global_find(n->s);
          if(!g) return is_known_fn(n->s);   /* F3-a-15 GLOBAL-UNKNOWN：函数名作值 → 符号地址 */
          if(g->adt&&type_kind(g->adt)==TY_ARRAY) return 1;   /* F3-a-14 GLOBAL-ARRAY：全局数组名退化为首地址 */
          if(g->adt&&(type_kind(g->adt)==TY_STRUCT||type_kind(g->adt)==TY_UNION)) return 0;   /* 结构体/联合体按地址：本组暂不收值 */
          /* F3-a-21 TERNARY 顺带根修：全局标量按字标量口径（double / unsigned / short /
           * long long 等旧路径走浮点或符号性语义的形态不得进 IR；此前一律 return 1）。 */
          return g->adt&&hir_scalar_word(g->adt); }
    }
    if(n->k==N_ADDR){
        /* F3-a 第十二片：& 取地址。旧路径 addr_of 支持所有已落栈局部（N_ADDR 在 collect_decls
         * 会把目标赶落栈；寄存器里的变量 old path 直接报错）、全局对象、以及成员（&p->x / &g.x）。
         * 数组/聚合体按地址的求值不走这里（它们本来就不经 N_ADDR）。 */
        if(!n->e) return 0;
        if(n->e->k==N_VAR){
            LocVar *v=findloc(n->e->s);
            /* F3-a-24 AGG-ADDR：&局部聚合体（struct/union）也放行——旧路径 addr_of 的局部变量分支
             * 只发 addr_add_off(r,8,v->off)，H_FRAME 发射同形；数组仍回退（数组名值上下文走首地址
             * 退化，不经 N_ADDR）。 */
            if(v) return ((v->spilled&&!v->is_vla)||(v->is_static&&v->g))&&v->adt!=NULL
                       &&type_kind(v->adt)!=TY_ARRAY;
            return global_find(n->e->s)!=NULL;
        }
        /* F3-a-31 ADDR-DEREF：&*p（对解引用取地址 = 指针值本身）。旧 addr_of 的 N_DEREF 分支：
         * `int a=eval(lv->e); return rwcopy(a);`（常驻寄存器要拷进临时）。 */
        if(n->e->k==N_DEREF&&n->e->e&&hir_expr_tree(n->e->e)) return 1;
        if(n->e->k==N_MEMBER){
            Node *m=n->e;
            Type *bt=ast_node_ty(m->l);
            TypeStruct *sd;
            int i;
            if(!m->arrow){
                Global *g;
                if(m->l->k!=N_VAR) return 0;
                /* F3-a-26 ADDR-MEMBER-LOCAL：&局部结构体.成员——本地结构体落栈槽（H_FRAME 基址）。
                 * 全局结构体仍走 H_SYM。 */
                { LocVar *lv=findloc(m->l->s);
                  if(lv){
                      if(!lv->adt||type_kind(lv->adt)!=TY_STRUCT||!lv->spilled) return 0;
                  } else {
                      g=global_find(m->l->s);
                      if(!g||!g->adt||type_kind(g->adt)!=TY_STRUCT) return 0;
                  } }
            } else {
                if(!hir_expr_tree(m->l)) return 0;
                if(bt) bt=type_base(bt);
            }
            if(!bt||type_kind(bt)!=TY_STRUCT||!type_struct_info(bt)) return 0;
            sd=type_struct_info(bt);
            for(i=0;i<sd->nfields;i++)
                if(sd->fields[i].name&&!strcmp(sd->fields[i].name,m->s)) return 1;
            return 0;
        }
        return n->e->k==N_INDEX&&hir_index_addr_ok(n->e);   /* W2.2-S5：&arr[i]（元素字标量或聚合体） */
    }
    if(n->k==N_DEREF){
        Type *bt=ast_node_ty(n->e);
        Type *ty=bt?type_base(bt):NULL;
        if(!ty) return 0;
        /* F3-a-21 顺带根修：解引用目标须字标量（double / long long 等不接）；W2.2-S8 收数组（值=首地址）。 */
        if(!hir_arr_val_ok(ty)) return 0;
        return hir_expr_tree(n->e);
    }
    if(n->k==N_INDEX){
        /* F3-a-27 INDEX：运行期下标（局部/全局数组与指针基址）读写进双轨。
         * 元素须字标量；下标为非常负常量或可降级表达式；局部数组须已落栈且非 VLA。 */
        Type *bt=ast_node_ty(n->l);
        Type *et=bt?type_base(bt):NULL;
        if(!et||!hir_arr_val_ok(et)) return 0;
        if(!n->r) return 0;
        if(n->r->k==N_NUM){ if(n->numw<0) return 0; }
        else if(!hir_expr_tree(n->r)) return 0;
        if(n->l->k==N_VAR){
            LocVar *lv=findloc(n->l->s);
            if(lv){
                if(lv->adt&&type_kind(lv->adt)==TY_ARRAY)
                    return ((lv->spilled&&!lv->is_vla&&!lv->is_static)||(lv->is_static&&lv->g))
                           &&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt));
                return hir_expr_tree(n->l);
            }
            { Global *g=global_find(n->l->s);
              if(!g||!g->adt) return 0;
              if(type_kind(g->adt)==TY_ARRAY)
                  return type_base(g->adt)&&hir_arr_val_ok(type_base(g->adt));
              if(type_kind(g->adt)==TY_PTR) return hir_expr_tree(n->l);
              return 0; }
        }
        return hir_expr_tree(n->l);
    }
    if(n->k==N_MEMBER){
        Type *bt=ast_node_ty(n->l);
        if(!n->arrow){
            /* F3-a-32 MEMBER-DOT-LOCAL：点号基址是结构体对象（全局 H_SYM 或落栈局部/形参 H_FRAME）。
             * T0c-2 片 3：多级点号链（h.a.id）——基址本身是点号成员表达式时按取址语境判据递归。 */
            Global *g;
            if(n->l->k==N_MEMBER||n->l->k==N_CALL){ if(!hir_dot_chain_ok(n->l)) return 0; }
            else if(n->l->k==N_INDEX&&hir_index_addr_ok(n->l)){ /* W2.2-S6：arr[i].f 的基址 */ }
            else if(n->l->k!=N_VAR) return 0;
            else { LocVar *lv=findloc(n->l->s);
              if(lv){
                  if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;
              } else {
                  g=global_find(n->l->s);
                  if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
              } }
        }
        if(n->arrow&&bt) bt=type_base(bt);     /* 只有箭头形态取被引用类型（点号基址就是结构体本身） */
        if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)||!type_struct_info(bt)) return 0;
        { TypeStruct *sd=type_struct_info(bt); int i;
          for(i=0;i<sd->nfields;i++)
              if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s))
                  /* F3-a-21 顺带根修：成员读入值必须是字标量（double / long / 位域等回退）。
                   * S18：_Complex 的 re/im 分量视图是 double、载荷是整数，硬排除（is_cx_part）。 */
                  return !is_cx_part(n)&&sd->fields[i].type
                         &&(hir_arr_val_ok(sd->fields[i].type)||hirl_is_rec(sd->fields[i].type))
                         ?(n->arrow?hir_expr_tree(n->l):1):0;   /* 点号：基址取地址，不再按值校验 */
        }
        return 0;
    }
    if(n->k==N_UN){
        if(!n->s) return 0;
        if((strcmp(n->s,"-")&&strcmp(n->s,"!")&&strcmp(n->s,"~"))
           ||(strcmp(n->s,"-")&&type_is_float_t(ast_node_ty(n->e)))) return 0;
        return hir_expr_tree(n->e);
    }
    if(n->k==N_SIZEOF){
        /* F3-a-25 SIZEOF：编译期折叠的 sizeof 按旧 eval_leaf 公式定值（类型形态取 cx->fty、
         * 串取 slen、其余取 expr_type_adt 的 type_size）；VLA/VMT 运行期步长形态仍回退。 */
        if(!n->s&&n->e){
            Node *e=n->e; LocVar *v=NULL; int vdepth=-1;
            if(e->k==N_VAR){ v=findloc(e->s); if(v&&v->is_vla) return 0; }
            else if(e->k==N_INDEX||e->k==N_DEREF){
                vmt_index_depth(e->k==N_INDEX?e->l:e->e,&v,&vdepth);
                if(rt_stride_off(v,vdepth)>=0) return 0;
            }
        }
        return 1;
    }
    if(n->k==N_IF){
        /* F3-a-21 TERNARY：值语境三目 cond ? a : b。条件走 hr_brfalse（同 if 口径）；两臂与结果都须是
         * 字标量；浮点/复数臂被臂谓词拒。W2.2-S2：条件位的无符号比较放行——hr_brfalse / hr_brtrue
         * 按操作数类型选 SLTU / SLT（镜像 gen_brfalse），原先那条「任一操作数无符号即回退」是过期判据。 */
        Type *rt;
        if(!n->cond||!n->then||!n->els) return 0;
        if(float_truth_ok(NULL,ast_node_ty(n->cond),NULL)
           ||expr_has_cx_part(n->cond)) return 0;      /* 浮点真值走 emit_ftruth，本片不镜像 */
        rt=ast_node_ty(n);
        if(!rt||!hir_scalar_word(rt)||type_is_float_t(rt)) return 0;
        return hir_expr_tree(n->cond)&&hir_expr_tree(n->then)&&hir_expr_tree(n->els);
    }
    if(n->k!=N_BIN||!n->s) return 0;
    {
        const char *op=n->s;
        int arith = !strcmp(op,"+")||!strcmp(op,"-")||!strcmp(op,"*")
                 || !strcmp(op,"/")||!strcmp(op,"%");
        int cmp = hir_cmp_op(op)>=0;
        int logic = !strcmp(op,"&&")||!strcmp(op,"||");
        int bit = !strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")
               || !strcmp(op,"<<")||!strcmp(op,">>");
        Type *lt=ast_node_ty(n->l), *rt=ast_node_ty(n->r);
        int lf=lt&&type_is_float_t(lt), rf=rt&&type_is_float_t(rt);
        /* S18：浮点数据面只接四则 (+ - * /) 与六比较；混合只接标量整数（I2F），
         * 其他一侧（指针/聚合/void）拒绝，不静默错编。 */
        if((!arith&&!cmp&&!logic&&!bit)
           ||((lf||rf)&&(!(arith||cmp)||(arith&&!strcmp(op,"%"))
              ||(lf&&!rf&&!(rt&&hir_int_target(rt)))
              ||(rf&&!lf&&!(lt&&hir_int_target(lt)))))) return 0;
        if(logic){
            /* F3-a 第十六片 SMALL-1：&& / || 短路。旧路径 eval_bin 的整数侧发射
             * （SLTU 真值 + 分支 + 落 0/1）逐条镜像；浮点真值（emit_ftruth）与复数
             * 本片不接，仍回退。 */
            if(float_truth_ok(NULL,ast_node_ty(n->l),NULL)
               ||float_truth_ok(NULL,ast_node_ty(n->r),NULL)) return 0;
            if(expr_has_cx_part(n->l)||expr_has_cx_part(n->r)) return 0;
        }
        if(!strcmp(op,"*")){
            int l=n->l&&n->l->k==N_NUM, r=n->r&&n->r->k==N_NUM;
            if(l!=r && !lf && !rf){
                /* F3-a 第九片：一侧字面量的乘法。旧路径对「小常量」走乘法强度削减
                 * （eval_bin 的 mul_chain_cost<=12 分支：mul_const_into 加法链 + 取负 +
                 * 落 TPOOL[d0]），IR 的 H_BIN 发射逐条镜像。不满足削减条件的（0/±1、
                 * 超 12 条链、不落 long long、另一侧也是字面量）旧路径走通用 MUL——
                 * 本片只在削减成立时放行，其余仍回退。 */
                Node *nm = l? n->l : n->r;
                /* DEF-HIR-STALE-01（④）：撤 0/±1、双字面量、cost>12 三道设计性回退——
                 * 乘法链 cost≤12 的削减在 H_BIN 发射里与旧路径同判据选路，其余形态两列
                 * 都走通用 MUL（arith_div 同族机制）；num_fits_ll 保留防 (long long)
                 * 截断误触削减（旧路径同守卫）。 */
                if(!nm||!num_fits_ll(nm)) return 0;
            }
        }
        if(!strcmp(op,"+")||!strcmp(op,"-")){
            /* 指针/数组参与加减：T0c-2 片 2b 起收「恰一侧指针的 ±」与「ptr-ptr 的 -」
             * （发射器三分支镜像 eval_bin）；其余组合仍拒——不静默错编。 */
            { int lp=hir_ptr_arith(ast_node_ty(n->l)), rp=hir_ptr_arith(ast_node_ty(n->r));
              if(lp&&rp){ if(strcmp(op,"-")) return 0; }
              else if(lp!=rp){ ; }
              else { ; } }
        }
    }
    return hir_expr_tree(n->l)&&hir_expr_tree(n->r);
}

/* 返回表达式：普通表达式树，或顶层单次调用（调用嵌进二元/一元的形态留下一批）。 */
/* RFC-M4-04 boundary: C AST return 表达式准入：读 N_RETURN 子表达式；保留 AST 边界。 */
static int hir_ret_expr_ok(Node *e){
    if(!e) return 0;
    if(e->k==N_CALL) return hir_call_fast_ok(e);
    /* 聚合体 ABI 批 A：return 聚合局部（值语境=首地址，H_LOCAL 聚合槽已带） */
    if(e->k==N_VAR){ LocVar *v=findloc(e->s);
        if(v&&v->adt&&hirl_is_rec(v->adt)&&v->spilled&&!v->is_vla&&!v->is_static) return 1; }
    return hir_expr_tree(e);
}

/* F3-a 第三片：通用标量语句树。收无调用体里的多语句块、int 局部声明、
 * 赋值/表达式语句、if 与循环；for / switch / 聚合体 / VLA 仍回退。
 * 叶子表达式判定沿用 hir_expr_tree（无调用）与 hir_call_fast_ok（顶层调用）。 */
/* RFC-M4-04 boundary:前置原型（AST→HIR 降低入口） */
static HirNode *hr_lower(Node *n, HirCtx *hc);
static int hr_sw_walk(HirNode *s, int phase, int cv, char **cl, int k, int cbase, const char *deflbl, int *hasdef);

/* RFC-M4-04 boundary: C AST 名字扫描：在表达式子树查 N_VAR/N_CALL 名；边界扫描。 */
static int hir_expr_mentions(Node *e, const char *name){
    if(!e) return 0;
    if(e->k==N_NUM||e->k==N_STR||e->k==N_SIZEOF) return 0;
    if(e->k==N_VAR) return e->s&&!strcmp(e->s,name);
    if(e->k==N_BIN||e->k==N_ASSIGN)
        return hir_expr_mentions(e->l,name)||hir_expr_mentions(e->r,name);
    if(e->k==N_UN||e->k==N_DEREF||e->k==N_ADDR||e->k==N_CAST)
        return hir_expr_mentions(e->e,name);
    if(e->k==N_INDEX)
        return hir_expr_mentions(e->l,name)||hir_expr_mentions(e->r,name);
    if(e->k==N_MEMBER) return hir_expr_mentions(e->l,name);
    if(e->k==N_CALL){
        int i;
        if(!e->cx) return 1;
        for(i=0;i<e->cx->nargs;i++) if(hir_expr_mentions(e->cx->args[i],name)) return 1;
        return 0;
    }
    if(e->els) return hir_expr_mentions(e->els,name);
    return 1;                                  /* 不认识的形态保守算「提到」 */
}

/* 赋值语句：左值必须是普通 int 局部；右值不得提到左值（避开 eval_store 的
 * x=x±y / x=x*k 目标驱动捷径），且只能是字面量、无调用表达式树或顶层快调用。 */
/* x = x / x = x ± 小常量 / x = x ± y：旧 eval_store 的目标驱动捷径形态。 */
/* RFC-M4-04 boundary: C AST 自更新右值准入：识别自更新 RHS 形态；边界判据。 */
static int hir_self_update_ok(Node *rhs, const char *name){
    if(!rhs) return 0;
    if(rhs->k==N_VAR) return rhs->s&&!strcmp(rhs->s,name);
    if(rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&rhs->l->s&&!strcmp(rhs->l->s,name)
       &&(!strcmp(rhs->s,"+")||!strcmp(rhs->s,"-"))){
        if(rhs->r&&rhs->r->k==N_NUM){
            /* DEF-HIR-BIGADD-01（③）：去 |c|≤1093 界——发射器对越界常量走「常量池装载 +
             * 就地 ADD/SUB」（与旧路径 x=x op y 同形），任意 leaf-ok 常量两轨逐字节相同。 */
            if(!hir_leaf_ok(rhs->r)) return 0;
            return 1;
        }
        if(rhs->r&&hir_expr_mentions(rhs->r,name)) return 0;
        return rhs->r&&hir_expr_tree(rhs->r);
    }
    /* DEF-HIR-STALE-01（④，2026-12-18）：x *= / /= / %= 放行——旧路径目标驱动只对 + - 与
     * 乘法链（cost≤12），其余走通用 eval_bin；IR 侧乘法链的 cost 条件在 H_BIN 发射里与
     * 旧路径同判据选路、通用 MUL/DIV/REM 已镜像（arith_div/arith_mod/mul_lit_* 锁在案）。
     * num_fits_ll 保留：>2^63 的乘数在两侧 (long long) 截断同形，但削减不成立走通用——
     * 保守起见不进 HIR。 */
    if(rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&rhs->l->s&&!strcmp(rhs->l->s,name)
       &&(!strcmp(rhs->s,"*")||!strcmp(rhs->s,"/")||!strcmp(rhs->s,"%"))){
        if(rhs->r&&rhs->r->k==N_NUM) return hir_leaf_ok(rhs->r);
        if(rhs->r&&hir_expr_mentions(rhs->r,name)) return 0;
        return rhs->r&&hir_expr_tree(rhs->r);
    }
    return 0;
}

/* ABI-1a：聚合体整块拷贝右值——局部/形参落栈的 struct/union 局部，类型与左值兼容。
 * 旧路径 eval_store 的 type_is_rec_t 分支取 addr_of(n->r)（局部聚合体=帧槽地址）。 */
/* RFC-M4-04 boundary: C AST 聚合拷贝右值准入：按 N_ASSIGN/N_INIT 的 Node 形态判定；保留 AST 边界。 */
static int hir_agg_copy_rhs_ok(Node *rhs, Type *dstty){
    LocVar *rv;
    if(!rhs||!type_is_rec_t(dstty)) return 0;
    if(rhs->k==N_CALL){
        /* 聚合体 ABI 批 C 改形（M3 侧同步，2026-12-19）：返回聚合体的调用作拷贝右值
         * `r = call` → H_S_COPY(H_FRAME(dst), CALL)——sret 暂存由 hir_sret_buf_walk
         * 配槽，发射序与 legacy 两步（目标地址先入临时、调用自带 CSAVE 暂存、
         * copy_words 进目标）逐字节相同（cpp_ir_dual「按值返回类类型」钉住）。 */
        Type *rt=call_ret_adt(rhs);
        /* DEF-HIR-ADMIT-EARLYRET-01：实参也要过调用判据，否则放行了也降不下去。 */
        return rt&&type_is_rec_t(rt)&&type_compatible(dstty,rt)&&hir_call_fast_ok(rhs);
    }
    if(rhs->k!=N_VAR||!rhs->s) return 0;
    rv=findloc(rhs->s);
    if(!rv||rv->is_static||rv->is_vla||!rv->adt||!rv->spilled) return 0;
    if(!type_is_rec_t(rv->adt)||type_is_volatile(rv->adt)) return 0;
    return type_compatible(dstty,rv->adt);
}

/* RFC-M4-04 boundary: C AST 赋值语句准入：读 N_ASSIGN 目标/右侧形状；保留 AST 边界。 */
static int hir_assign_stmt_ok(Node *as){
    LocVar *v;
    if(!as||as->k!=N_ASSIGN||!as->l||!as->r
       ||type_is_float_t(ast_node_ty(as->l))||type_is_float_t(ast_node_ty(as->r))) return 0;
    if(as->l->k==N_MEMBER){
        /* F3-a 第七片：成员左值（p->x / g.x）。类型必须是 int 标量（char/bool 归 CHAR-BOOL 片）；
         * 右值不得提到基址变量——旧路径的复合赋值（p->x = p->x + 1）有专门通道（地址只求一次），
         * 本片不复制那条通道，遇到即回退。 */
        Type *mt=ast_node_ty(as->l);
        if(!mt||(!hir_scalar_word(mt)&&!type_is_rec_t(mt))) return 0;
        if(as->l->arrow){
            if(!hir_expr_tree(as->l->l)) return 0;              /* 基址表达式要能降级 */
        } else if(as->l->l->k==N_MEMBER){
            /* T0c-2 片 3：多级点号链的成员赋值（h.a.id = v）——基址按取址语境判据递归。 */
            if(!hir_dot_chain_ok(as->l->l)) return 0;
        } else if(as->l->l->k==N_INDEX&&hir_index_addr_ok(as->l->l)){
            /* W2.2-S6：arr[i].f = v 的基址 —— 下标元素（结构体）取址判据 */
        } else {
            Global *g;
            if(as->l->l->k!=N_VAR) return 0;
            /* F3-a-32 MEMBER-DOT-LOCAL：局部/形参结构体成员左值（落栈 H_FRAME 基址）。 */
            { LocVar *lv=findloc(as->l->l->s);
              if(lv){
                  if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;
              } else {
                  g=global_find(as->l->l->s);
                  if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
              } }
        }
        /* DEF-HIR-ASSIGN-HOLE-01（① 判据洞，2026-12-18）：复合赋值排除**不做基址限制**——旧路径
         * eval_store 的「地址只求一次」通道对任何非 N_VAR 左值触发（n->r->l==lv && lv->k!=N_VAR），
         * 链式成员（p->next->v += 1）与调用基址（getp()->v += 5）此前判走 HIR 却字节不同
         * （X1-T0b-2 审计与本子批探针实测：1351/1355、1089/1109）。与 DEREF/INDEX 两支的
         * 无条件排除同口径；显式自赋值（rhs 左因子是独立解析的节点，指针不等）不受影响。 */
        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */
        if(!type_is_rec_t(mt)&&as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(!type_is_rec_t(mt)&&as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return type_is_rec_t(mt)?hir_agg_copy_rhs_ok(as->r,mt):hir_expr_tree(as->r);
    }
    if(as->l->k==N_DEREF){
        /* F3-a-22 DEREF-WRITE：解引用左值 `*p = v`（显式形态两次求指针值，镜像 eval_store 的
         * N_DEREF 分支：先求 RHS，再求地址、存）；复合赋值（解析期展开成 N_BIN 且左因子与左值
         * 同一节点，`*p += 1`）走旧路径「地址只求一次」帧槽通道，同 SMALL-2 口径仍回退。
         * ABI-1a：解引用聚合体左值 = 局部聚合体右值走整块拷贝（H_S_COPY）。 */
        Type *lt=ast_node_ty(as->l);
        if(!lt) return 0;
        if(type_is_rec_t(lt)){
            if(!as->l->e||!hir_expr_tree(as->l->e)) return 0;
            if(as->r->k==N_BIN&&as->r->l==as->l) return 0;
            return hir_agg_copy_rhs_ok(as->r,lt);
        }
        if(!hir_scalar_word(lt)) return 0;
        if(!as->l->e||!hir_expr_tree(as->l->e)) return 0;
        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */
        if(as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return hir_expr_tree(as->r);
    }
    if(as->l->k==N_INDEX){
        /* F3-a-27 INDEX：下标左值显式赋值 `d[i] = v`（局部/全局数组与指针基址；显式两次求址，
         * 镜像 eval_store 的 N_INDEX 分支：先求 RHS，再 addr_of 求下标地址、store_mem）；
         * 复合赋值（解析期展开成 N_BIN 且左因子与左值同一节点，`p[i] += 1`）走旧路径
         * 「地址只求一次」帧槽通道，同 SMALL-2 口径仍回退。 */
        Type *lt=ast_node_ty(as->l);
        if(!lt||(!hir_scalar_word(lt)&&!type_is_rec_t(lt))) return 0;
        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */
        if(!(type_is_rec_t(lt)?hir_index_addr_ok(as->l):hir_expr_tree(as->l))) return 0;
        if(!type_is_rec_t(lt)&&as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(!type_is_rec_t(lt)&&as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return type_is_rec_t(lt)?hir_agg_copy_rhs_ok(as->r,lt):hir_expr_tree(as->r);
    }
    if(as->l->k!=N_VAR) return 0;
    v=findloc(as->l->s);
    if(!v||v->is_static){
        /* F3-a 第八片：全局标量/指针左值（g = v）。旧路径走 store_glob（无快路径）：
         * 先求右值，再 ADDI SCRATCH, ZERO, g 后 store_mem——IR 侧逐条镜像。
         * W2.2-S15：函数内 static 局部 = 全局区存储，同一条 store_glob 路径。 */
        Global *g=v?(v->is_static?v->g:NULL):global_find(as->l->s);
        if(!g||!g->adt) return 0;
        if(!hir_scalar_word(g->adt)||type_is_volatile(g->adt)) return 0;
        if(as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return hir_expr_tree(as->r);
    }
    if(v->is_vla||!v->adt) return 0;
    if(type_is_rec_t(v->adt)){
        if(!v->spilled||type_is_volatile(v->adt)) return 0;
        return hir_agg_copy_rhs_ok(as->r,v->adt);
    }
    if(!hir_scalar_word(v->adt)||type_is_volatile(v->adt)) return 0;
    if(hir_expr_mentions(as->r,as->l->s)&&!hir_self_update_ok(as->r,as->l->s)){
        /* DEF-HIR-STALE-01（④）：提到左值但非捷径形态（x = f(x)、x = -x、x = y + x……）
         * 旧路径走通用存储（x=g(); 的调用发射与通用 BIN 已镜像）——按一般表达式判据放行。 */
        if(!hir_expr_tree(as->r)) return 0;
    }
    if(as->r->k==N_NUM) return hir_leaf_ok(as->r);
    if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);
    return hir_expr_tree(as->r);
}

/* W2.2-S17 初始化列表准入校验：只收 init 引擎能按 legacy 字节序列镜像的形态
 *（排除浮点/复数初始值、聚合体整体源的受限形态等）；未通过则回落旧路径。 */
/* RFC-M4-04 boundary: C AST 初始化列表准入：读 N_INITLIST 及其项；按类型/节点形状判定，保留 AST 边界。 */
static int hir_init_list_ok(Type *adt, Node *ini){
    int n0, n, i, ok=1;
    if(!adt||type_is_volatile(adt)||type_is_float_t(adt)||type_has_complex(adt)) return 0;
    n0=init_list_expand(adt,0,ini); n=SYM.NISTEP;
    SYM.ICONSUME_DEPTH++;
    for(i=n0;i<n&&ok;i++){
        InitStep st=SYM.ISTEPS[i];
        if(!st.adt||!st.item||type_is_float_t(st.adt)||type_has_complex(st.adt)){ ok=0; break; }
        if(st.item->k==N_STR){
            if(type_kind(st.adt)==TY_ARRAY&&is_char_array_t(st.adt)) continue;
            if(type_kind(st.adt)==TY_PTR) continue;
            ok=0; break;    /* W2.3：串→标量/非指针叶子回退旧路径，让 init_str_check 报诊断 */
        }
        if(expr_has_cx_part(st.item)){ ok=0; break; }
        { Type *it=ast_node_ty(st.item);
          if(it&&type_is_float_t(it)){ ok=0; break; }
        }
        if(struct_of(st.adt)&&init_item_whole(st.item,st.adt)){
            if(st.item->k==N_CALL){ if(!hir_call_fast_ok(st.item)){ ok=0; break; } continue; }
            if(st.item->k==N_VAR){
                LocVar *rv=findloc(st.item->s);
                if(!rv||!rv->adt||!rv->spilled||rv->is_static||rv->is_vla
                   ||!type_is_rec_t(rv->adt)||!type_compatible(st.adt,rv->adt)){ ok=0; break; }
                continue;
            }
            ok=0; break;
        }
        if(!hir_expr_tree(st.item)){ ok=0; break; }
    }
    SYM.ICONSUME_DEPTH--;
    return ok;
}

/* RFC-M4-04 boundary: C AST 声明语句准入：读 N_DECL/dx->dinit 项；边界。 */
static int hir_decl_stmt_ok(Node *d){
    int i;
    if(!d||d->k!=N_DECL||!d->dx) return 0;
    for(i=0;i<d->dx->ndecls;i++){
        LocVar *v=findloc(d->dx->dnames[i]);
        Node *ini=d->dx->dinit?d->dx->dinit[i]:NULL;
        if(!v||v->is_vla||!v->adt||(v->is_static&&(!v->g||ini||struct_of(v->adt)))) return 0;
        if(v->is_static) continue;   /* W2.2-S15：hoist 后的 static 声明无运行期初值（全局区初始化）；聚合体 static 后置回退 */
        if(!ini){
            /* F3-a-24 AGG-ADDR / F3-a-27 INDEX：无初值的局部聚合体 / 数组声明只占栈槽、不发码
             * （旧路径 gen_stmt N_DECL 的 `if(!dinit) continue`），与字标量无初值声明同样可进 IR。 */
            if(type_is_volatile(v->adt)) return 0;
            if(!hir_scalar_word(v->adt)&&!struct_of(v->adt)&&type_kind(v->adt)!=TY_ARRAY) return 0;
            continue;
        }
        if(type_is_volatile(v->adt)) return 0;
        if(ini->k==N_INITLIST&&v->spilled&&hir_init_list_ok(v->adt,ini)) continue;   /* W2.2-S17：本地数组/聚合体初始化（下路 init 引擎） */
        /* 聚合体 ABI 批 B：带初值的聚合声明——初值须是聚合值源（快调用 / 落栈聚合局部）；
           标量口径不变。 */
        if(struct_of(v->adt)){
            /* DEF-HIR-ADMIT-EARLYRET-01（2026-12-20）：这个声明符合格只说明它自己，
             * 后面的声明符继续查（此前在这里 return 整条声明的结论）。 */
            if(ini->k==N_CALL){ if(!hir_call_fast_ok(ini)) return 0; }
            else if(ini->k==N_VAR){ LocVar *sv=findloc(ini->s);
                if(!(sv&&sv->adt&&hirl_is_rec(sv->adt)&&sv->spilled)) return 0; }
            else return 0;
            continue;
        }
        if((!hir_scalar_word(v->adt)
           &&!(type_kind(v->adt)==TY_ARRAY&&ini->k==N_STR&&is_char_array_t(v->adt)))
           ||(ini->k==N_STR&&type_kind(v->adt)!=TY_PTR&&type_kind(v->adt)!=TY_ARRAY)) return 0;   /* W2.3：串叶子非法目标回退旧路径报诊断 */
        if(ini->k==N_NUM){ if(!hir_leaf_ok(ini)) return 0; continue; }
        if(!hir_expr_tree(ini)) return 0;
    }
    return 1;
}

/* F3-a 第十八片 SMALL-3：语句位置的 ++/--（整型局部/成员/全局；值位置与指针 ++ 仍回退）。
 * 旧路径 eval_store 的 N_PREINC/N_POSTINC 有专用发射序列（表达式值丢弃但仍发旧值拷贝），
 * IR 侧经 H_S_EVAL 的 sub（1=前置 / 2=后置）与 u.slot（±1 步长）标记，发射逐字节镜像。 */
/* RFC-M4-03：++/-- 左值判据（语句位置与值位置共用——INT/CHAR/PTR 的局部/全局/成员；
 * volatile 拒；_Bool 拒=真依赖）。 */
/* RFC-M4-04 boundary: C AST 非变量左值 ++/-- 准入：读 N_DEREF/N_INDEX 形态；边界判据。 */
static int hir_incdec_mem_ok(Node *lv){
    Type *t;
    if(lv->k==N_DEREF){
        t=ast_node_ty(lv);
        if(!t||type_is_volatile(t)) return 0;
        if(!(type_kind(t)==TY_INT||type_kind(t)==TY_CHAR||type_kind(t)==TY_PTR||hir_lint_t(t))) return 0;
        return lv->e&&hir_expr_tree(lv->e);
    }
    if(lv->k==N_INDEX){
        t=ast_node_ty(lv);
        if(!t||type_is_volatile(t)) return 0;
        if(!(type_kind(t)==TY_INT||type_kind(t)==TY_CHAR||type_kind(t)==TY_PTR||hir_lint_t(t))) return 0;
        return hir_index_addr_ok(lv);
    }
    return 0;
}
/* RFC-M4-04 boundary: C AST ++/-- 左值准入：读 N_VAR/N_MEMBER/N_DEREF 左值形态；边界。 */
static int hir_incdec_lv_ok(Node *lv){
    if(!lv) return 0;
    if(lv->k==N_VAR){
        LocVar *v=findloc(lv->s);
        if(v){
            if(v->is_static||v->is_vla||!v->adt) return 0;
            /* DEF-HIR-STALE-01（④）：char 局部放行（LB/SB 窄化按槽类型，审计 5 变体
             * 含回绕实测同形）；_Bool 自增是真依赖（++b; b++ 字节不同）仍拒。
             * T0c-2 片 2a：指针局部放行——H_S_EVAL 发射器的 inc 镜像 inc_step_add
             * （pointee 缩放 ×元素大小），红锁 ptr_inc_stmt* 实测裁决。
             * W2.2-S1：其余 9-tryte 整型放行（局部 / 全局 / 成员；_Bool 仍拒）。 */
            return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR
                    ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);
        }
        { Global *g=global_find(lv->s);
          if(!g||!g->adt) return 0;
          return (type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR||hir_lint_t(g->adt))
                 && !type_is_volatile(g->adt); }
    }
    if(lv->k==N_MEMBER){
        Type *mt=ast_node_ty(lv);
        if(!mt||!(type_kind(mt)==TY_INT||hir_lint_t(mt))||type_is_volatile(mt)) return 0;
        if(lv->arrow){ if(!hir_expr_tree(lv->l)) return 0; }
        else {
            /* DEF-HIR-STALE-01（④）：局部结构体基址放行（H_FRAME 同形——addr_of 的
             * 局部结构体分支已镜像；全局基址口径不变）。 */
            if(lv->l->k!=N_VAR) return 0;
            { LocVar *b=findloc(lv->l->s);
              if(b){ if(!b->adt||type_kind(b->adt)!=TY_STRUCT||!b->spilled) return 0; }
              else { Global *g=global_find(lv->l->s);
                     if(!g||!g->adt||type_kind(g->adt)!=TY_STRUCT) return 0; } }
        }
        return 1;
    }
    return hir_incdec_mem_ok(lv);
}

/* RFC-M4-04 boundary: C AST ++/-- 语句准入：按 N_PREINC/N_POSTINC 节点判；边界。 */
static int hir_incdec_stmt_ok(Node *e){
    if(!e||(e->k!=N_PREINC&&e->k!=N_POSTINC)||!e->e) return 0;
    return hir_incdec_lv_ok(e->e);
}

/* test66 小批（值位置复合赋值）的左值面：局部/全局 int·char·指针、解引用
 * （指针表达式可降级，cv3 的地址只求一次通道）；volatile 拒。成员/落栈之外的
 * 形态不在本批（honest scope，x1-m4-03-recon.md §九）。
 * W2.2-S1：局部 / 全局的其余 9-tryte 整型放行（hir_lint_t）。 */
/* RFC-M4-04 boundary: C AST 复合赋值左值准入：读 N_ASSIGN 形态；边界。 */
static int hir_compound_lv_ok(Node *lv){
    if(!lv) return 0;
    if(lv->k==N_VAR){
        LocVar *v=findloc(lv->s);
        if(v){
            if(v->is_static||v->is_vla||!v->adt) return 0;
            return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR
                    ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt))&&!type_is_volatile(v->adt);
        }
        { Global *g=global_find(lv->s);
          if(!g||!g->adt) return 0;
          return (type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR||hir_lint_t(g->adt))
                 &&!type_is_volatile(g->adt); }
    }
    if(lv->k==N_DEREF){
        /* cv3：解引用左值——指针表达式可降级（__cmpd 槽由 collect_decls 同判据分配） */
        return lv->e&&hir_expr_tree(lv->e);
    }
    return 0;
}

/* RFC-M4-04 boundary:前置原型（C AST 表达式树准入） */
static int hir_expr_tree(Node *n);   /* 前置 */

/* test66 小批：值位置复合赋值判据——解析器把 a+=b 无条件解糖成 a = a+b 且左值节点
 * 共享指针（parse_assign 的 x->l=l 复用），故形态 = 自引用普通赋值（n->r->l == n->l
 * 指针恒等，覆盖 var 与 deref 两侧）；*= / /= / %= 值位置不在本批（honest scope）。 */
/* W2.2-S9：值位置普通赋值（`(d[i] = s[i])`、链式 `a = b = 0`）的准入——左值面与语句赋值同口径
 * （局部/全局标量、解引用、下标、成员；volatile/static/VLA/聚合体拒），右值走一般表达式树。 */
/* RFC-M4-04 boundary: C AST 值位置赋值准入：N_ASSIGN 目标/右值形态；边界。 */
static int hir_assign_val_ok(Node *as){
    Type *lt;
    if(!as||as->k!=N_ASSIGN||!as->l||!as->r
       ||type_is_float_t(ast_node_ty(as->l))||type_is_float_t(ast_node_ty(as->r))) return 0;
    if(as->l->k==N_MEMBER){
        Type *mt=ast_node_ty(as->l);
        if(!mt||!hir_scalar_word(mt)) return 0;
        if(as->l->arrow){ if(!hir_expr_tree(as->l->l)) return 0; }
        else if(as->l->l->k==N_MEMBER){
            if(!hir_dot_chain_ok(as->l->l)) return 0;
        } else if(as->l->l->k==N_INDEX&&hir_index_addr_ok(as->l->l)){ }
        else {
            Global *g;
            if(as->l->l->k!=N_VAR) return 0;
            { LocVar *lv=findloc(as->l->l->s);
              if(lv){
                  if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;
              } else {
                  g=global_find(as->l->l->s);
                  if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
              } }
        }
        return hir_expr_tree(as->r);
    }
    if(as->l->k==N_DEREF){
        lt=ast_node_ty(as->l);
        if(!lt||!hir_scalar_word(lt)) return 0;
        if(!as->l->e||!hir_expr_tree(as->l->e)) return 0;
        return hir_expr_tree(as->r);
    }
    if(as->l->k==N_INDEX){
        lt=ast_node_ty(as->l);
        if(!lt||!hir_scalar_word(lt)) return 0;
        if(!hir_expr_tree(as->l)) return 0;
        return hir_expr_tree(as->r);
    }
    if(as->l->k!=N_VAR) return 0;
    { LocVar *v=findloc(as->l->s);
      if(v){
          if(v->is_static||v->is_vla||!v->adt) return 0;
          if(!hir_scalar_word(v->adt)||type_is_volatile(v->adt)) return 0;
          return hir_expr_tree(as->r);
      } }
    { Global *g=global_find(as->l->s);
      if(!g||!g->adt) return 0;
      if(!hir_scalar_word(g->adt)||type_is_volatile(g->adt)) return 0;
      return hir_expr_tree(as->r); }
}
/* RFC-M4-04 boundary: C AST 值位置复合赋值准入：N_ASSIGN 形态；边界。 */
static int hir_compound_val_ok(Node *e){
    if(!e||e->k!=N_ASSIGN||!e->l||!e->r) return 0;
    if(e->r->k!=N_BIN||e->r->l!=e->l) return hir_assign_val_ok(e);   /* W2.2-S9：值位置普通赋值 */
    if(strcmp(e->r->s,"+")&&strcmp(e->r->s,"-")) return 0;
    if(!hir_compound_lv_ok(e->l)) return 0;
    return hir_expr_tree(e->r->r);
}

/* RFC-M4-03：值位置 ++/-- 判据——左值面与语句位置同一套；进 hir_expr_tree 后
 * decl-init/赋值右值/调用实参/条件位的接点全部自动生效。 */
/* RFC-M4-04 boundary: C AST 值位置 ++/-- 准入：读 N_PREINC/N_POSTINC；边界。 */
static int hir_incdec_val_ok(Node *e){
    if(!e||(e->k!=N_PREINC&&e->k!=N_POSTINC)||!e->e) return 0;
    return hir_incdec_lv_ok(e->e);
}

/* RFC-M4-04 boundary: C AST 表达式语句准入：N_EXPR 形状；边界。 */
static int hir_expr_stmt_ok(Node *e){
    for(;e;e=e->els){
        if(e->k==N_ASSIGN){ if(!hir_assign_stmt_ok(e)) return 0; continue; }
        if(e->k==N_PREINC||e->k==N_POSTINC){ if(!hir_incdec_stmt_ok(e)) return 0; continue; }
        if(e->k==N_CALL){ if(!hir_call_fast_ok(e)) return 0; continue; }
        if(!hir_expr_tree(e)) return 0;
    }
    return 1;
}

/* W2.2-S2：条件位的无符号比较放行。原判据另有一条「顶层是无符号比较即回退」，是过期判据——
 * 条件发射器 hr_brfalse / hr_brtrue 早已按操作数类型选 SLTU / SLT（镜像 gen_brfalse / gen_brtrue
 * 的 uns 规则）。红锁 tests/hir_cond_unsigned.py（4 种无符号类型 + 2 个有符号对照 × 17 形态）。 */
/* RFC-M4-04 boundary: C AST 条件位表达式准入：N_IF/循环条件子树形态；边界。 */
static int hir_cond_tree_ok(Node *c){
    /* S18：裸浮点真值（if/while/for 的浮点标量条件）需要 emit_ftruth 的入口水位镜像，
     * 本片不接；浮点比较结果是 int，正常放行。 */
    if(!c||!hir_expr_tree(c)||float_truth_ok(NULL,ast_node_ty(c),NULL)) return 0;
    return 1;
}

/* F3-a-23 FOR-CONT：旧路径 N_FOR 的 cont 标签在 DEF-FOR-ALIGN-01 后已与 IR 的 for 形态同序
 * （start、cont、end，step 在 cont 之后）；带 continue 的 for 体经只读探针验证两轨逐字节相同，
 * 故撤去「循环体内无本层 continue」限制（原 hir_has_own_cont，本片删除）。 */

/* RFC-M4-04 boundary: C AST 语句树准入总入口：递归 NodeKind；边界层（拒绝即整函数回退）。 */
static int hir_tree_ok(Node *st, int depth){
    if(!st||depth>64) return 0;
    if(st->k==N_BLOCK){
        int i, save=CG.CUR_SCOPE, ok=1;
        if(!st->lx) return 0;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        for(i=0;i<st->lx->nitems;i++)
            if(!hir_tree_ok(st->lx->items[i],depth+1)){ ok=0; break; }
        CG.CUR_SCOPE=save;
        return ok;
    }
    if(st->k==N_DECL) return hir_decl_stmt_ok(st);
    if(st->k==N_EXPR) return hir_expr_stmt_ok(st->expr);
    if(st->k==N_RETURN) return !st->expr||hir_ret_expr_ok(st->expr);
    if(st->k==N_IF){
        if(!hir_cond_tree_ok(st->cond)) return 0;
        if(!hir_tree_ok(st->then,depth+1)) return 0;
        if(st->els&&!hir_tree_ok(st->els,depth+1)) return 0;
        return 1;
    }
    if(st->k==N_WHILE||st->k==N_DOWHILE){
        if(!hir_cond_tree_ok(st->cond)) return 0;
        return hir_tree_ok(st->stmt,depth+1);
    }
    if(st->k==N_BREAK||st->k==N_CONT) return 1;
    if(st->k==N_FOR){
        int save=CG.CUR_SCOPE, ok=1;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        if(st->cond&&!hir_cond_tree_ok(st->cond)) ok=0;
        if(ok&&st->init) ok=st->init->k==N_DECL?hir_decl_stmt_ok(st->init):hir_expr_stmt_ok(st->init);
        if(ok&&st->step&&!hir_expr_stmt_ok(st->step)) ok=0;
        if(ok&&!hir_tree_ok(st->stmt,depth+1)) ok=0;
        CG.CUR_SCOPE=save;
        return ok;
    }
    if(st->k==N_SWITCH){
        int i, seen=0, ndef=0, ok=1, save=CG.CUR_SCOPE;
        if(!st->cond||!hir_expr_tree(st->cond)||!st->lx) return 0;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        for(i=0;i<st->lx->nitems&&ok;i++){
            Node *it=st->lx->items[i];
            if(it->k==N_CASE){ seen=1; continue; }
            if(it->k==N_DEFAULT){ if(ndef) ok=0; ndef=1; seen=1; continue; }
            if(!seen||!hir_tree_ok(it,depth+1)) ok=0;
        }
        CG.CUR_SCOPE=save;
        return ok;
    }
    return 0;
}

/* DEF-HIR-NEGCASE-01（2026-12-18）：tri_wide → HirWord 的唯一转换。此前各站点
 * w.lo=(unsigned long long)numw 只写低位——符号位丢进零扩展（宿主列回读成大正数，
 * case -1 被当成 +2^64-1 落 default）、|v|≥2^63 的高位被截断。负号进 neg、绝对值
 * 按 2^64 乘除拆 hi/lo（E 锁禁移位：宿主是二进制位移、目标是 ×3^k/÷3^k，两列
 * 语义不同——乘除同义，load_imm128 的 3^20 分段同族）；消费侧一律经 hr_wide_of
 * 还原。guest 列 tri_uw 是 45-trit 无符号字、容得下 2^64，hi 上界 ~80，两列同源。 */
#define TRI_HW ((tri_uw)18446744073709551615ULL + (tri_uw)1)   /* 2^64：hi/lo 拆分基 */
static HirWord hr_word_of(tri_wide v){
    HirWord w;
    tri_uw a;
    memset(&w,0,sizeof w);
    if(v<0){ w.neg=1; a=(tri_uw)(-v); } else a=(tri_uw)v;
    w.hi=(unsigned long long)(a/TRI_HW);
    w.lo=(unsigned long long)(a%TRI_HW);
    return w;
}

/* HirWord → tri_wide 的唯一还原（hr_word_of 的逆）。此前各站点 (tri_wide)w.lo
 * 在宿主列把负数零扩展成大正数（常量池判重、乘法削减、ADDI 界判全被带偏）。 */
static tri_wide hr_wide_of(HirWord w){
    tri_uw a=(tri_uw)w.lo + (tri_uw)w.hi*TRI_HW;
    tri_wide v=(tri_wide)a;
    return w.neg?-v:v;
}

/* 左值的**地址**（不是值）：局部变量 → H_LOCAL；成员（p->x / g.x）→ H_MEMBER（不带 load）。
 * 旧路径的地址序列：成员 = rwcopy(基址) + addr_add_off(成员偏移)（addr_of 的 N_MEMBER 分支），
 * IR 的 H_MEMBER 发射逐条同形。局部结构体的地址（&s）本片不接——H_LOCAL 给的是值不是地址。 */
/* F3-a-27 INDEX：下标地址节点（H_INDEX 发射 = 旧 addr_of 的 N_INDEX 分支）。
 * 数组基址（全局 H_SYM / 局部落栈 H_FRAME）与指针基址（值表达式）；下标可为非常负常量或
 * 可降级表达式。元素大小缩放与水位回退在 H_INDEX 发射里镜像 addr_of（es==1 不乘）。 */
/* RFC-M4-04 boundary: C AST→HirNode 降低助手：把 N_INDEX 地址节点转为 HIR 节点（需 Node* 输入）。 */
static HirNode *hr_index_addr(Node *lv, HirCtx *hc){
    Type *bt=ast_node_ty(lv->l);
    Type *et=bt?type_base(bt):NULL;
    HirNode *base=NULL, *idx, *ix;
    HirWord w;
    if(!et||!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION
              ||type_kind(et)==TY_ARRAY)||!lv->r) return NULL;
    /* W2.2-S6：聚合体元素取址（arr[i].f 的基址）也允许 */
    if(lv->l->k==N_VAR){
        LocVar *v=findloc(lv->l->s);
        if(v){
            if(v->is_vla||!v->adt) return NULL;
            if(type_kind(v->adt)==TY_ARRAY){
                if(v->is_static){
                    if(!v->g||!type_base(v->adt)
                       ||!(hir_scalar_word(type_base(v->adt))||type_kind(type_base(v->adt))==TY_STRUCT
                           ||type_kind(type_base(v->adt))==TY_UNION
                           ||type_kind(type_base(v->adt))==TY_ARRAY)) return NULL;
                    memset(&w,0,sizeof w);
                    base=hir_sym(hc,v->g->name,w);
                    if(!base) return NULL;
                    base->ty=type_ptr(CX.types,v->adt,0);
                } else {
                    if(!v->spilled||!type_base(v->adt)
                       ||!(hir_scalar_word(type_base(v->adt))||type_kind(type_base(v->adt))==TY_STRUCT
                           ||type_kind(type_base(v->adt))==TY_UNION
                           ||type_kind(type_base(v->adt))==TY_ARRAY)) return NULL;
                    base=hir_new(hc,H_FRAME);
                    if(!base) return NULL;
                    base->u.slot=(int)(v-CG.LOC); base->ty=type_ptr(CX.types,v->adt,0);
                }
            } else base=hr_lower(lv->l,hc);
        } else {
            Global *g=global_find(lv->l->s);
            if(!g||!g->adt) return NULL;
            if(type_kind(g->adt)==TY_ARRAY){
                memset(&w,0,sizeof w);
                base=hir_sym(hc,lv->l->s,w);
                if(!base) return NULL;
                base->ty=type_ptr(CX.types,g->adt,0);
            } else if(type_kind(g->adt)==TY_PTR) base=hr_lower(lv->l,hc);
            else return NULL;
        }
    } else base=hr_lower(lv->l,hc);
    if(!base) return NULL;
    if(lv->r->k==N_NUM){
        w=hr_word_of(lv->r->numw);
        idx=hir_const(hc,ast_node_ty(lv->r),w);
    } else idx=hr_lower(lv->r,hc);
    if(!idx) return NULL;
    ix=hir_new(hc,H_INDEX);
    if(!ix) return NULL;
    ix->a=base; ix->b=idx; ix->ty=type_ptr(CX.types,et,0);
    return ix;
}

/* RFC-M4-04 boundary: C AST→HirNode 降低助手：左值地址统一转换（Node* 输入，HIR 输出）。 */
static HirNode *hir_lvalue_addr(Node *lv, HirCtx *hc){
    if(lv->k==N_INDEX) return hr_index_addr(lv,hc);
    if(lv->k==N_VAR){
        LocVar *v=findloc(lv->s);
        HirNode *loc;
        if(!v){
            Global *g=global_find(lv->s);
            HirWord w;
            if(!g||!g->adt||type_kind(g->adt)==TY_ARRAY||type_kind(g->adt)==TY_STRUCT
               ||type_kind(g->adt)==TY_UNION) return NULL;
            memset(&w,0,sizeof w);
            loc=hir_sym(hc,lv->s,w);
            if(!loc) return NULL;
            loc->ty=type_ptr(CX.types,g->adt,0);
            return loc;
        }
        if(v->is_static&&v->g){
            HirWord w;
            memset(&w,0,sizeof w);
            loc=hir_sym(hc,v->g->name,w);
            if(!loc) return NULL;
            loc->ty=type_ptr(CX.types,v->adt,0);
            return loc;
        }
        loc=hir_new(hc,H_LOCAL); if(!loc) return NULL;
        loc->u.slot=(int)(v-CG.LOC); loc->ty=v->adt;
        return loc;
    }
    if(lv->k==N_MEMBER){
        Type *bt=ast_node_ty(lv->l), *mt=ast_node_ty(lv);
        HirNode *base, *m, *sym;
        TypeStruct *sd;
        int off=-1,i;
        if(lv->arrow&&bt) bt=type_base(bt);     /* 同谓词：点号不取被引用类型 */
        sd=bt?type_struct_info(bt):NULL;
        if(!sd||!mt) return NULL;
        for(i=0;i<sd->nfields;i++)
            if(sd->fields[i].name&&!strcmp(sd->fields[i].name,lv->s)){ off=(int)sd->fields[i].offset; break; }
        if(off<0) return NULL;
        if(lv->arrow){
            if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)) return NULL;   /* 基址必须指向结构体/联合体 */
            base=hr_lower(lv->l,hc);
            if(!base) return NULL;
        } else if(lv->l->k==N_MEMBER){
            /* T0c-2 片 3：链的中间基址取址（H_MEMBER 的 ty 已是 ptr(成员结构体)）。 */
            base=hir_lvalue_addr(lv->l,hc);
            if(!base) return NULL;
        } else if(lv->l->k==N_INDEX){
            /* W2.2-S6：arr[i].f 的基址 = 下标元素地址（H_INDEX）。 */
            base=hr_index_addr(lv->l,hc);
            if(!base) return NULL;
        } else {
            LocVar *lvv=findloc(lv->l->s);
            Global *g=NULL;
            HirWord w;
            if(lv->l->k!=N_VAR) return NULL;
            /* F3-a-26 ADDR-MEMBER-LOCAL：点号基址可以是落栈局部结构体（H_FRAME）或全局结构体（H_SYM）；
             * 同名局部遮蔽全局——局部存在但不合条件即回退，不改查全局。 */
            if(lvv){
                if(!lvv->spilled||!lvv->adt||(type_kind(lvv->adt)!=TY_STRUCT&&type_kind(lvv->adt)!=TY_UNION)) return NULL;
                base=hir_new(hc,H_FRAME);
                if(!base) return NULL;
                base->u.slot=(int)(lvv-CG.LOC); base->ty=type_ptr(CX.types,lvv->adt,0);
            } else {
                g=global_find(lv->l->s);
                if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return NULL;
                memset(&w,0,sizeof w);
                sym=hir_sym(hc,lv->l->s,w);
                if(!sym) return NULL;
                sym->ty=type_ptr(CX.types,g->adt,0);
                base=sym;
            }
        }
        m=hir_new(hc,H_MEMBER); if(!m) return NULL;
        m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;
        return m;
    }
    if(lv->k==N_DEREF){
        /* F3-a-22：解引用左值的地址 = 指针表达式的值（旧路径 eval_store 的 N_DEREF 分支：
         * `int pa=eval(lv->e)`）；节点 ty 保持指针类型（H_S_STORE 用 type_base(ty) 取被存类型）。 */
        if(!lv->e) return NULL;
        return hr_lower(lv->e,hc);
    }
    return NULL;
}

/* W2.2-S9（含 S7）：二元运算符 → H_BIN 子码（低位深助手：位运算 & / | 用表达式私有码 -5 / -6，
 * H_OP_AND/OR 保留给短路 && / ||，与 X1 文本 AND/OR 同；^ / << / >> 用既有 H_OP_XOR / SHL / SHR）。 */
static int hr_bin_sub(const char *s){
    if(!s) return H_OP_MOD;
    if(!strcmp(s,"+")) return H_OP_ADD;
    if(!strcmp(s,"-")) return H_OP_SUB;
    if(!strcmp(s,"*")) return H_OP_MUL;
    if(!strcmp(s,"/")) return H_OP_DIV;
    if(!strcmp(s,"&&")) return H_OP_AND;
    if(!strcmp(s,"||")) return H_OP_OR;
    if(!strcmp(s,"&")) return -5;
    if(!strcmp(s,"|")) return -6;
    if(!strcmp(s,"^")) return H_OP_XOR;
    if(!strcmp(s,"<<")) return H_OP_SHL;
    if(!strcmp(s,">>")) return H_OP_SHR;
    return H_OP_MOD;
}
/* W2.2-S9：复合赋值的 H_BIN 私有编码（-HirBinOp 式）：-3 += / -4 -=（既有），
 * -105 *= / -106 /= / -107 %%= / -108 &=（TAND）/ -109 |=（TOR）/ -110 ^= / -111 <<= / -112 >>=。
 * 发射器 hr_emit_compound_raw 按本表还原 bin.sub（位运算 TAND/TOR 的表达式码是 -5/-6）。 */
static int hr_compound_sub(const char *op){
    if(!op) return 0;
    if(!strcmp(op,"+")) return -3;
    if(!strcmp(op,"-")) return -4;
    if(!strcmp(op,"*")) return -105;
    if(!strcmp(op,"/")) return -106;
    if(!strcmp(op,"%%")) return -107;
    if(!strcmp(op,"&")) return -108;
    if(!strcmp(op,"|")) return -109;
    if(!strcmp(op,"^")) return -110;
    if(!strcmp(op,"<<")) return -111;
    if(!strcmp(op,">>")) return -112;
    return 0;
}
/* W2.2-S9：复合赋值值节点（语句位置与值位置共用）。非平凡左值（成员/解引用/下标）用
 * collect_decls 分配的 __cmpd 槽（strsym 1 基）——发射器地址恰一次 + 两侧经槽，镜像旧
 * eval_store 的地址一次通道；变量左值 u.slot=0。 */
/* RFC-M4-04 boundary: C AST→HirNode 降低助手：复合赋值节点生成（需 Node* 输入）。 */
static HirNode *hr_compound_node(Node *e, HirCtx *hc){
    int sub=hr_compound_sub(e->r->s);
    HirNode *lv, *b, *nd;
    if(!sub) return NULL;
    if(e->l->k!=N_VAR&&!e->strsym) return NULL;
    lv=hir_lvalue_addr(e->l,hc);
    if(!lv) return NULL;
    b=hr_lower(e->r->r,hc);
    if(!b) return NULL;
    nd=hir_new(hc,H_BIN);
    if(!nd) return NULL;
    nd->sub=sub; nd->a=lv; nd->b=b;
    nd->ty=ast_node_ty(e->l);
    nd->u.slot=e->strsym;
    return nd;
}
/* RFC-M4-04 boundary: C AST→HirNode 降低：表达式链/逗号链展开需 AST 形状。 */
static HirNode *hir_expr_chain_lower(Node *e, HirCtx *hc){
    HirNode *seq=NULL;
    for(;e;e=e->els){
        HirNode *sn, *val; HirWord w;
        if(e->k==N_ASSIGN){
            HirNode *loc;
            if(type_is_rec_t(ast_node_ty(e->l))){
                /* ABI-1a：聚合体拷贝赋值 → H_S_COPY(dst 地址, src 地址, ty=聚合体类型)。
                 * 镜像 eval_store 的 type_is_rec_t 分支：dst=addr_of(lv)（N_DEREF 经 rwcopy），
                 * src=addr_of(rhs)（局部聚合体 → H_FRAME 帧槽地址）。 */
                HirNode *dst, *src;
                if(e->l->k==N_VAR){
                    LocVar *lv=findloc(e->l->s);
                    if(!lv||!lv->spilled||!lv->adt) return NULL;
                    dst=hir_new(hc,H_FRAME);
                    if(!dst) return NULL;
                    dst->u.slot=(int)(lv-CG.LOC); dst->ty=type_ptr(CX.types,lv->adt,0);
                } else if(e->l->k==N_DEREF){
                    HirNode *p=hr_lower(e->l->e,hc), *b;
                    if(!p) return NULL;
                    b=hir_new(hc,H_BIN);
                    if(!b) return NULL;
                    b->sub=-2; b->a=p; b->ty=type_ptr(CX.types,ast_node_ty(e->l),0);
                    dst=b;
                } else if(e->l->k==N_INDEX||e->l->k==N_MEMBER){
                    dst=hir_lvalue_addr(e->l,hc);
                    if(!dst) return NULL;
                } else return NULL;
                if(e->r&&e->r->k==N_VAR){
                    LocVar *rv=findloc(e->r->s);
                    if(!rv||!rv->spilled||!rv->adt) return NULL;
                    src=hir_new(hc,H_FRAME);
                    if(!src) return NULL;
                    src->u.slot=(int)(rv-CG.LOC); src->ty=type_ptr(CX.types,rv->adt,0);
                } else if(e->r&&e->r->k==N_CALL){
                    /* 聚合体 ABI 批 C 改形：返回聚合体的调用作拷贝右值——a0=暂存缓冲
                       地址（hir_sret_buf_walk 配槽），H_S_COPY 发射序与 legacy 两步同。 */
                    src=hr_lower(e->r,hc);
                    if(!src) return NULL;
                } else return NULL;
                sn=hir_stmt(hc,H_S_COPY,dst,src,NULL);
                if(!sn) return NULL;
            } else if(e->l->k!=N_VAR&&e->r&&e->r->k==N_BIN&&e->r->l==e->l){
                /* W2.2-S9：非平凡左值的语句位置复合赋值——镜像 eval_store 地址一次通道
                 * （collect_decls 的 __cmpd 槽）；复合节点作值求值、结果丢弃。 */
                HirNode *cn=hr_compound_node(e,hc);
                if(!cn) return NULL;
                sn=hir_stmt(hc,H_S_EVAL,cn,NULL,NULL);
            } else {
                loc=hir_lvalue_addr(e->l,hc);    /* 局部变量或成员左值（地址） */
                if(!loc) return NULL;
                if(e->r->k==N_NUM){ w=hr_word_of(e->r->numw);
                    val=hir_const(hc,ast_node_ty(e->r),w); }
                else val=hr_lower(e->r,hc);
                if(!val) return NULL;             /* DEF-HIR-DROP-NULLSTMT-01：赋值右值降不下去 = 整条失败 */
                sn=hir_stmt(hc,H_S_STORE,loc,val,NULL);
                if(sn&&e->l->k==N_DEREF) sn->sub=1;   /* F3-a-22：地址来自解引用值（非局部槽/成员地址节点） */
            }
        } else if(e->k==N_PREINC||e->k==N_POSTINC){
            /* F3-a-18 SMALL-3：语句位置 ++/-- → H_S_EVAL(sub=1 前置/2 后置, u.slot=±1) */
            HirNode *lv=hir_lvalue_addr(e->e,hc);
            if(!lv) return NULL;
            if(e->e->k==N_DEREF){
                HirNode *w=hir_new(hc,H_BIN);
                if(!w) return NULL;
                w->sub=-2; w->a=lv; w->ty=type_ptr(CX.types,ast_node_ty(e->e),0);
                lv=w;
            }
            sn=hir_stmt(hc,H_S_EVAL,lv,NULL,NULL);
            if(sn){ sn->sub=(e->k==N_POSTINC)?2:1; sn->u.slot=(int)e->numw; }
        } else {
            /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：语句位置的表达式降不下去同样回传——
             * 此前把空节点塞进 H_S_EVAL，发射器报 internal: HIR null expr。 */
            HirNode *v=hr_lower(e,hc);
            if(!v) return NULL;
            sn=hir_stmt(hc,H_S_EVAL,v,NULL,NULL);
        }
        if(!sn) return NULL;
        seq=seq?hir_stmt(hc,H_S_SEQ,seq,sn,NULL):sn;
    }
    return seq?seq:hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);
}

/* W2.2-S17：本地数组/聚合体初始化 lowering——镜像 legacy gen_stmt N_DECL / gen_init_at
 * 的运行期发射序。私有 H_S_STORE sub 编码（C 前端内部，X1 生产者不产生）：
 *   sub=2 直落帧偏移标量存（u.slot=绝对帧偏移，ty=元素类型；b=值）
 *   sub=3 整对象零填（a=H_FRAME(v)；按 legacy 逐 byte store_off(0,...,slot_char_t())）
 *   sub=4 char 数组字符串拷入（b=H_SYM(__strocc_k)，ty=数组类型，u.slot=起始偏移，quals=slen）
 *   sub=5 聚合体整块拷贝到帧偏移（b=源地址值，ty=聚合类型，u.slot=绝对帧偏移） */
static HirNode *hr_init_add(HirCtx *hc, HirNode *seq, HirNode *n){
    if(!n) return seq;
    return seq?hir_stmt(hc,H_S_SEQ,seq,n,NULL):n;
}
static HirNode *hr_init_dummy0(HirCtx *hc){
    HirWord w;
    memset(&w,0,sizeof w);
    return hir_const(hc,type_basic(CX.types,TY_INT),w);
}
/* RFC-M4-04 boundary: C AST→HirNode 降低助手：初始化列表构建需 Node* 树（按类型/偏移展开）。 */
static void hr_init_build(HirCtx *hc, Type *adt, int off, Node *init, HirNode *base,
                          HirNode **seq, int *slot, int *ok){
    if(!*ok) return;
    if(init&&init->k==N_INITLIST){
        int n0=init_list_expand(adt,off,init), nd=SYM.NISTEP, i;
        SYM.ICONSUME_DEPTH++;
        for(i=n0;i<nd&&*ok;i++){
            InitStep st=SYM.ISTEPS[i]; int sub=0;
            hr_init_build(hc,st.adt,st.off,st.item,base,seq,&sub,ok);
        }
        SYM.ICONSUME_DEPTH--;
        return;
    }
    if(init&&init->k==N_STR&&init_str_check(adt,init)){ *ok=0; return; }
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type *el_t=adt; while(el_t&&type_kind(el_t)==TY_ARRAY) el_t=type_base(el_t);
        int es=(int)type_size(el_t);
        int isc=is_char_t(el_t);
        if(init&&init->k==N_STR&&isc){
            int dst=off+(*slot)*es;
            int cap=(es>0?(int)(type_size(adt)/es):0);
            int ncopy=init->slen; if(ncopy>cap) ncopy=cap;
            char sb[64]; HirWord w0; HirNode *sym,*nd;
            snprintf(sb,sizeof sb,"__strocc_%d",init->strsym);
            memset(&w0,0,sizeof w0);
            sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w0);
            if(!sym){ *ok=0; return; }
            sym->ty=type_ptr(CX.types,type_basic(CX.types,TY_CHAR),0);
            nd=hir_stmt(hc,H_S_STORE,base,sym,NULL);
            if(!nd){ *ok=0; return; }
            nd->sub=4; nd->u.slot=dst; nd->ty=adt; nd->quals=(unsigned)ncopy;
            *seq=hr_init_add(hc,*seq,nd);
            return;
        }
        if(init&&el_t&&type_is_float_t(el_t)){ *ok=0; return; }
        { HirNode *val=hr_lower(init,hc), *nd;
          if(!val){ *ok=0; return; }
          nd=hir_stmt(hc,H_S_STORE,base,val,NULL);
          if(!nd){ *ok=0; return; }
          nd->sub=2; nd->u.slot=off+(*slot)*es; nd->ty=el_t;
          *seq=hr_init_add(hc,*seq,nd);
          (*slot)++;
          return;
        }
    }
    if(adt&&type_is_float_t(adt)){ *ok=0; return; }
    if(adt&&type_has_complex(adt)){ *ok=0; return; }
    if(init&&expr_has_cx_part(init)){ *ok=0; return; }
    if(struct_of(adt)&&init&&init_item_whole(init,adt)){
        HirNode *val=hr_lower(init,hc), *nd;
        if(!val){ *ok=0; return; }
        nd=hir_stmt(hc,H_S_STORE,base,val,NULL);
        if(!nd){ *ok=0; return; }
        nd->sub=5; nd->u.slot=off; nd->ty=adt;
        *seq=hr_init_add(hc,*seq,nd);
        return;
    }
    { HirNode *val=hr_lower(init,hc), *nd;
      if(!val){ *ok=0; return; }
      nd=hir_stmt(hc,H_S_STORE,base,val,NULL);
      if(!nd){ *ok=0; return; }
      nd->sub=2; nd->u.slot=off; nd->ty=adt;
      *seq=hr_init_add(hc,*seq,nd);
      return;
    }
}

/* RFC-M4-04 boundary: C AST→HirNode 降低树根：语句树递归转 HIR；需 AST 输入。 */
static HirNode *hir_tree_lower(Node *st, HirCtx *hc, int depth){
    if(!st||depth>64) return NULL;
    if(st->k==N_BLOCK){
        int save=CG.CUR_SCOPE, i;
        HirNode *slots[24], *seq=NULL;
        int nsl=0;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        for(i=0;i<st->lx->nitems;i++){
            HirNode *n=hir_tree_lower(st->lx->items[i],hc,depth+1), *cur;
            /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：子语句降不下去 = 整块失败，调用方据此整函数回退。
             * 此前把空返回当「没有可发的代码」跳过——声明初始化被整条丢掉，函数照发、裁决照报走了 IR。 */
            if(!n){ CG.CUR_SCOPE=save; return NULL; }
            /* W2.3：块语句链按二进制合并成平衡 H_S_SEQ（发射/校验递归深度 O(log n)）——
             * 200k 语句的长函数左深链会把发射器栈打爆（cc_trampo far 源默认开闸即崩）。 */
            cur=n;
            { int lv=0;
              while(lv<nsl&&slots[lv]){
                  HirNode *mg=hir_stmt(hc,H_S_SEQ,slots[lv],cur,NULL);
                  if(!mg){ CG.CUR_SCOPE=save; return NULL; }
                  slots[lv]=NULL; cur=mg; lv++;
              }
              if(lv>=24){ CG.CUR_SCOPE=save; return NULL; }
              slots[lv]=cur; if(lv>=nsl) nsl=lv+1;
            }
        }
        for(i=nsl-1;i>=0;i--) if(slots[i]){
            seq=seq?hir_stmt(hc,H_S_SEQ,seq,slots[i],NULL):slots[i];
            if(!seq){ CG.CUR_SCOPE=save; return NULL; }
        }
        CG.CUR_SCOPE=save;
        return seq?seq:hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);   /* 空块=空语句链 */
    }
    if(st->k==N_DECL){
        HirNode *slots[24], *seq=NULL;
        int i, nsl=0;
        for(i=0;i<st->dx->ndecls;i++){
            Node *ini=st->dx->dinit?st->dx->dinit[i]:NULL;
            LocVar *v;
            HirNode *loc, *val, *sn;
            HirWord w;
            if(!ini) continue;
            v=findloc(st->dx->dnames[i]);
            if(!v) return NULL;
            if(v->spilled&&(ini->k==N_INITLIST
               ||(type_kind(v->adt)==TY_ARRAY&&ini->k==N_STR&&is_char_array_t(v->adt)))){
                HirNode *base=hir_new(hc,H_FRAME), *node=NULL;
                int ok=1, slot=0;
                if(!base) return NULL;
                base->u.slot=(int)(v-CG.LOC); base->ty=type_ptr(CX.types,v->adt,0);
                if(ini->k==N_INITLIST){
                    HirNode *d=hr_init_dummy0(hc), *z;
                    if(!d) return NULL;
                    z=hir_stmt(hc,H_S_STORE,base,d,NULL);
                    if(!z) return NULL;
                    z->sub=3; z->ty=NULL;
                    node=hr_init_add(hc,node,z);
                }
                hr_init_build(hc,v->adt,v->off,ini,base,&node,&slot,&ok);
                if(!ok||!node) return NULL;
                sn=node;
            } else {
                loc=hir_new(hc,H_LOCAL);
                if(!loc) return NULL;
                loc->u.slot=(int)(v-CG.LOC); loc->ty=v->adt;
                if(ini->k==N_NUM){
                    w=hr_word_of(ini->numw);
                    val=hir_const(hc,ast_node_ty(ini),w);
                } else val=hr_lower(ini,hc);
                /* S18：声明初始化的整浮转换显式化（H_CONV；u.slot=0 = 镜像 legacy 非落栈字面量
                 * 初始化 d0 入口捕获 / 显式 cast 入口；u.slot=1 = 求值后按当前 TDN 转换，镜像
                 * gen_init_at / legacy N_DECL 通用路径在 eval(init) 之后取 d0 的次序）。 */
                {   Type *adt=v->adt, *ivt=ini?ast_node_ty(ini):NULL;
                    if(val&&adt&&ivt&&!expr_has_cx_part(ini)
                       &&!type_is_complex_t(adt)&&!type_is_complex_t(ivt)
                       &&type_kind(adt)!=TY_PTR&&type_kind(adt)!=TY_ARRAY
                       &&!struct_of(adt)&&!hirl_is_rec(adt)
                       &&type_is_float_t(ivt)!=type_is_float_t(adt)){
                        int ck=hir_conv_classify(ivt,adt,H_CTX_INIT);
                        if(ck!=H_CONV_ILLEGAL){
                            HirNode *cv=hir_conv(hc,ck,adt,val);
                            if(cv){ cv->u.slot=(!v->spilled&&ini->k==N_NUM)?0:1; val=cv; }
                        }
                    } }
                sn=hir_stmt(hc,H_S_STORE,loc,val,NULL);
                if(!val||!sn) return NULL;
                sn->c=loc;                              /* 标记：声明初始化（非赋值语句）——见 H_S_STORE 发射 */
            }
            { int lv=0;
              while(lv<nsl&&slots[lv]){
                  HirNode *mg=hir_stmt(hc,H_S_SEQ,slots[lv],sn,NULL);
                  if(!mg) return NULL;
                  slots[lv]=NULL; sn=mg; lv++;
              }
              if(lv>=24) return NULL;
              slots[lv]=sn; if(lv>=nsl) nsl=lv+1;
            }
        }
        for(i=nsl-1;i>=0;i--) if(slots[i]){
            seq=seq?hir_stmt(hc,H_S_SEQ,seq,slots[i],NULL):slots[i];
            if(!seq) return NULL;
        }
        return seq?seq:hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);
    }
    if(st->k==N_EXPR) return hir_expr_chain_lower(st->expr,hc);
    if(st->k==N_RETURN){
        /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：带值 return 的值降不下去 = 失败。
         * 此前空值被当成不带值的 return——`return g(...)[0];` 变成 `return;`，函数照发。 */
        HirNode *v=NULL;
        if(st->expr){ v=hr_lower(st->expr,hc); if(!v) return NULL; }
        return hir_stmt(hc,H_S_RETURN,v,NULL,NULL);
    }
    if(st->k==N_IF){
        HirNode *c=hr_lower(st->cond,hc);
        HirNode *t=hir_tree_lower(st->then,hc,depth+1);
        HirNode *el=NULL;
        /* DEF-HIR-DROP-NULLSTMT-01：else 支降不下去 = 失败。此前它与「没有 else」同为空，
         * `if (c) a; else <降不下去>;` 的 else 支被整支丢掉。 */
        if(st->els){ el=hir_tree_lower(st->els,hc,depth+1); if(!el) return NULL; }
        if(!c||!t) return NULL;
        return hir_stmt(hc,H_S_IF,c,t,el);
    }
    if(st->k==N_WHILE||st->k==N_DOWHILE){
        HirNode *c=hr_lower(st->cond,hc);
        HirNode *b=hir_tree_lower(st->stmt,hc,depth+1);
        HirNode *lp;
        if(!c||!b) return NULL;
        lp=hir_stmt(hc,H_S_LOOP,c,b,NULL);
        if(lp) lp->sub=(st->k==N_WHILE)?H_LOOP_WHILE:H_LOOP_DO_WHILE;
        return lp;
    }
    if(st->k==N_FOR){
        int save=CG.CUR_SCOPE;
        HirNode *init, *cond, *body, *step, *lp;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        init=st->init?(st->init->k==N_DECL?hir_tree_lower(st->init,hc,depth+1)
                                           :hir_expr_chain_lower(st->init,hc)):NULL;
        cond=st->cond?hr_lower(st->cond,hc):NULL;
        body=hir_tree_lower(st->stmt,hc,depth+1);
        /* step 恒非空：没有 step 的 for（`for(;x;)` / `for(;;)`）也要走 for 形态——
         * 旧路径的 N_FOR 一样发那个空的 cont 标签，缺了它两轨标签编号就错一位。
         * 空链用空 H_S_SEQ 占位（发射时无指令）。 */
        step=st->step?hir_expr_chain_lower(st->step,hc):hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);
        CG.CUR_SCOPE=save;
        if((st->init&&!init)||(st->cond&&!cond)||!body||!step) return NULL;
        /* DEF-FOR-ALIGN-01（2026-12-15）：step 放第三个槽 c（c 非空 = for 形态），
         * 不折进循环体——旧路径 gen_stmt 的 N_FOR 是「体 → cont 标签 → step → 回跳」，
         * 那个空的 cont 标签也要发，否则两轨的标签编号与字节不同。 */
        lp=hir_stmt(hc,H_S_LOOP,cond,body,step);
        if(lp) lp->sub=H_LOOP_WHILE;         /* 先判条件；c 非空时按 for 形态发射 */
        return init?hir_stmt(hc,H_S_SEQ,init,lp,NULL):lp;
    }
    if(st->k==N_SWITCH){
        HirNode *cond=hr_lower(st->cond,hc), *segs=NULL, *cur=NULL;
        int save=CG.CUR_SCOPE, i;
        if(!cond) return NULL;
        if(st->scope) CG.CUR_SCOPE=st->scope;   /* case 体声明属于 switch 作用域 */
        for(i=0;i<st->lx->nitems;i++){
            Node *it=st->lx->items[i];
            if(it->k==N_CASE||it->k==N_DEFAULT){
                HirNode *seg;
                if(it->k==N_CASE){
                    HirWord w=hr_word_of(it->numw);
                    seg=hir_stmt(hc,H_S_CASE,hir_const(hc,slot_int_t(),w),NULL,NULL);
                    if(seg&&!seg->a) seg=NULL;
                } else seg=hir_stmt(hc,H_S_DEFAULT,NULL,NULL,NULL);
                if(!seg){ CG.CUR_SCOPE=save; return NULL; }
                cur=seg; segs=segs?hir_stmt(hc,H_S_SEQ,segs,cur,NULL):cur;
            } else {
                HirNode *sn=hir_tree_lower(it,hc,depth+1);
                if(!sn){ CG.CUR_SCOPE=save; return NULL; }
                cur->b=cur->b?hir_stmt(hc,H_S_SEQ,cur->b,sn,NULL):sn;
            }
        }
        CG.CUR_SCOPE=save;
        return hir_stmt(hc,H_S_SWITCH,cond,segs,NULL);
    }
    if(st->k==N_BREAK) return hir_stmt(hc,H_S_BREAK,NULL,NULL,NULL);
    if(st->k==N_CONT) return hir_stmt(hc,H_S_CONTINUE,NULL,NULL,NULL);
    return NULL;
}

/* 字面量：镜像 eval_leaf 的 N_NUM（常量预装表 → tacq + load_imm128）。 */
static int hr_emit_const(tri_wide v){
    int i;
    for(i=0;i<CG.CC_N;i++) if(CG.CC_V[i]==v) return CG.CC_R[i];
    {
        int r=tacq();
        load_imm128(r,v);
        return r;
    }
}

static const char *hr_bin_insn(int sub){
    if(sub==H_OP_ADD) return "ADD";
    if(sub==H_OP_SUB) return "SUB";
    if(sub==H_OP_MUL) return "MUL";
    if(sub==H_OP_DIV) return "DIV";
    return "REM";
}

static const char *hr_cmp_insn(int sub){
    switch(sub){
    case H_CMP_LT: return "<";
    case H_CMP_LE: return "<=";
    case H_CMP_GT: return ">";
    case H_CMP_GE: return ">=";
    case H_CMP_EQ: return "==";
    default:       return "!=";
    }
}

static void hr_brfalse(HirNode *c, const char *lbl);
static void hr_brtrue(HirNode *c, const char *lbl);
/* RFC-M4-04 boundary:前置原型（AST→HIR 降低入口） */
static HirNode *hr_lower(Node *n, HirCtx *hc);
static int hr_emit_expr(HirNode *n);

/* test66 小批（值位置复合赋值）：H_BIN sub=-3(+=)/-4(-=) 的发射器。
 * a = 左值地址节点（变量左值 = H_LOCAL / H_SYM 节点，u.slot==0；非平凡左值 = hir_lvalue_addr
 * 的地址表达式，u.slot ≥1 = collect_decls 为本站点分配的 __cmpd 槽，1 基）；b = rhs；
 * ty = 左值对象类型。
 * 结构 = 旧路径 eval_store(N_ASSIGN) 的决策树镜像（复合赋值在解析期展开成 lv = lv op r）：
 *   ① 捷径面（legacy「目标驱动求值」）：寄存器常驻的变量左值 × 非指针对象——x ± 小常量 →
 *      一条 ADDI；x ± y → 右值求值（越界常量走常量池）后就地 ADD/SUB，临时全部释放；
 *   ② 通用路径：v = eval(lv op r)——读左值与 rhs 合成一个 H_BIN 交给 hr_emit_expr（指针算术
 *      缩放、大常量常量池、char 装载扩展沿用表达式发射器 = 旧 eval_bin 的同一份镜像），再按
 *      左值种类存储（落栈 / 常驻寄存器回拷 / 全局）；非平凡左值 = 地址只求一次 → 存 __cmpd 槽 →
 *      两侧经槽（旧路径的合成 *槽 节点）。
 * 此前按 cv0–cv3 四形态手写指令序列，三处与旧路径不符（2026-12-20 值位置复合赋值矩阵探针）：
 *   DEF-HIR-CVAL-DEREF-01  `(*p += …)`（p 是指针变量）的 a 是 H_LOCAL 值节点，被当成变量左值
 *     就地更新指针 p 本身——判据 = u.slot（变量左值 0，非平凡左值 ≥1），地址落可写临时（rwcopy）；
 *   DEF-HIR-CVAL-CONST-01  cv1/cv3 对 -= 的常量 rhs 先取负再发 SUB（双重取负：g -= 3 算成 g + 3）；
 *   DEF-HIR-CVAL-PTR-01    指针对象的左值（p += 1、*pp += 1）裸加不缩放（旧路径的捷径面不含指针，
 *     走 eval_bin 的缩放分支）；另 cv1 的大常量进临时而非常量池、收口 TDN=0 而非 d1。
 * raw 纪律 = 就地更新 + 返回自然寄存器；value 纪律 = raw（hr_emit_compound_val）。
 * 逐形态镜像探针见 x1-m4-03-recon.md §九；矩阵红锁 = hir_dual cmpnd_val_*。 */
static int hr_is_compound_sub(int sub){
    return sub==-3||sub==-4||(sub<=-105&&sub>=-112);
}
static int hr_compound_bin_sub(int sub){
    if(sub==-3) return H_OP_ADD;
    if(sub==-4) return H_OP_SUB;
    switch(sub){
    case -105: return H_OP_MUL;
    case -106: return H_OP_DIV;
    case -107: return H_OP_MOD;
    case -108: return -5;
    case -109: return -6;
    case -110: return H_OP_XOR;
    case -111: return H_OP_SHL;
    default:   return H_OP_SHR;
    }
}
static int hr_word_to_ll(HirWord w,long long *out){
    if(w.hi) return 0;
    if(!w.neg){
        if(w.lo>9223372036854775807ULL) return 0;
        *out=(long long)w.lo; return 1;
    }
    if(w.lo>9223372036854775808ULL) return 0;
    if(w.lo==9223372036854775808ULL) *out=(-9223372036854775807LL-1);
    else *out=-(long long)w.lo;
    return 1;
}
/* HIR 侧的 node_const_int 镜像：H_CONST（非 sizeof 折叠）或 H_UN NEG(H_CONST)。 */
static int hr_const_int_node(HirNode *n,long long *out){
    HirNode *a;
    if(!n) return 0;
    if(n->op==H_CONST&&n->sub!=-1) return hr_word_to_ll(n->u.w,out);
    if(n->op!=H_UN||n->sub!=H_OP_NEG) return 0;
    a=n->a;
    if(!a||a->op!=H_CONST||a->sub==-1) return 0;
    { long long v; if(!hr_word_to_ll(a->u.w,&v)) return 0; *out=-v; return 1; }
}
static int hr_emit_compound_raw(HirNode *n){
    HirNode *lv=n->a;
    Type *oty=n->ty?n->ty:slot_int_t();          /* 左值对象类型 */
    const char *ins=(n->sub==-3)?"ADD":"SUB";
    HirNode ld, bin, sl;                          /* 合成节点：栈上构造，不进 HIR 文本 */
    int v, d1;
    /* ① 捷径面：寄存器常驻的变量左值 × 非指针对象（legacy 的 !tg->spilled && !type_is_ptr_t） */
    if((n->sub==-3||n->sub==-4)&&lv->op==H_LOCAL&&n->u.slot==0){
        LocVar *w=&CG.LOC[lv->u.slot];
        int scr=0;
        if(!w->spilled&&!(w->adt&&type_is_ptr_t(w->adt))) scr=1;
        if(scr){
            /* cv0/cv2：寄存器常驻——rhs 先求值（当前水位），就地 ADDI/ADD。
             * 常量 rhs：|c| ≤ 1093 → ADDI（-= 取负后相加）；越界常量与非常量同走 BIN 形。 */
            if(n->b->op==H_CONST && n->b->sub!=-1){
                long long c=(long long)hr_wide_of(n->b->u.w);
                if(n->sub==-4) c=-c;
                if(c>=-1093 && c<=1093){ emit_ri("ADDI", w->reg, w->reg, (int)c); return w->reg; }
            }
            {   /* x = x ± y：右值求值后就地 ADD/SUB，临时全部释放（legacy 的 CG.TDN=0） */
                int b=hr_emit_expr(n->b);
                emit_rr(ins, w->reg, w->reg, b);
                CG.TDN=0;
                return w->reg;
            }
        }
    }
    /* ② 通用路径 */
    memset(&ld,0,sizeof ld);
    memset(&bin,0,sizeof bin);
    memset(&sl,0,sizeof sl);
    ld.op=H_LOAD; ld.ty=oty;
    bin.op=H_BIN; bin.sub=hr_compound_bin_sub(n->sub);
    bin.a=&ld; bin.b=n->b; bin.ty=oty;
    if(n->u.slot>=1){
        /* 非平凡左值：地址恰一次 → 存 __cmpd 槽 → 释放地址临时（CG.TDN=d0）→ 两侧经槽。
         * 地址序列 = rwcopy(hr_emit_expr(lv))（旧 addr_of 的 N_DEREF 分支：常驻寄存器拷进
         * 临时；调用结果 / H_INDEX / H_MEMBER / 落栈装载的结果本就在临时池，rwcopy 原样）。 */
        LocVar *h=&CG.LOC[n->u.slot - 1];   /* 复合节点 u.slot=1 基 strsym（lv 是左值节点：CALL 的 u 是 call 指针） */
        Type *st=h->adt?h->adt:slot_int_t();
        int d0=CG.TDN;
        int pa=rwcopy(hr_emit_expr(lv));
        store_off(pa, 8, h->off, st);
        CG.TDN=d0;
        sl.op=H_LOCAL; sl.u.slot=n->u.slot - 1; sl.ty=st;
        ld.a=&sl;                              /* 读 = *槽（旧路径的合成 N_DEREF(N_VAR 槽)） */
    } else if(lv->op==H_LOCAL){
        ld=*lv;                                /* 变量值节点：寄存器常驻直取 / 落栈装载 */
    } else {
        ld.a=lv;                               /* 全局：H_LOAD(H_SYM) = load_glob 镜像 */
    }
    v=hr_emit_expr(&bin);
    d1=CG.TDN;
    if(n->u.slot>=1){
        int pa=hr_emit_expr(&sl);              /* 槽重载进 rhs 腾出的临时（LW t1） */
        store_mem(v, pa, 0, oty);
    } else if(lv->op==H_LOCAL){
        LocVar *w=&CG.LOC[lv->u.slot];
        if(w->spilled) store_off(v, 8, w->off, w->adt);
        else if(w->reg!=v) emit_ri("ADDI", w->reg, v, 0);
    } else {
        Global *g=global_find(lv->u.symref->name);
        if(!g){ fprintf(stderr,"trirv_cc: internal: HIR 复合赋值全局缺失\n"); exit(1); }
        store_glob(v, g);
    }
    CG.TDN=d1;                                 /* 丢弃地址临时，保留值（legacy 同序） */
    if(oty&&type_kind(oty)==TY_BITINT){
        if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI",c,v,0); v=c; }
        bitint_canon_t(oty,v);
    }
    v=bool_canon_value(oty, v);
    return v;
}

/* W2.2-S9：值位置普通赋值（H_BIN sub=-7）的发射器——镜像旧 eval_store 的 N_ASSIGN：
 * 目标驱动捷径（局部常驻寄存器 × 非指针对象：常量 / x=x±c / x=x*c / x=x±y / x=另一常驻 var）→
 * 通用路径（v=eval(rhs); d1=TDN; 整浮转换; 按左值种类存储; TDN=d1; bitint/bool 归一; return v）。
 * 左值节点 a：H_LOCAL（局部，含落栈）/ H_SYM（全局）/ 其余为地址表达式（H_MEMBER/H_INDEX/指针值）。 */
static int hr_assign_rsafe(int op){
    switch(op){
    case H_LOCAL: case H_SYM: case H_CONST: case H_BIN: case H_CALL:
    case H_LOAD: case H_UN: case H_CONV: case H_INDEX: case H_MEMBER:
        return 1;
    default: return 0;
    }
}
static int hr_emit_assign_val(HirNode *n){
    Type *lvty=n->ty?n->ty:slot_int_t();
    HirNode *lv=n->a, *rhs=n->b, *ra, *rb;
    int v, d1, direct_local=0, direct_global=0, rop, is_bin;
    Global *dg=NULL;
    if(lv->op==H_LOCAL&&lv->ty==lvty) direct_local=1;
    if(lv->op==H_SYM){
        dg=global_find(lv->u.symref->name);
        if(dg&&dg->adt==lvty){
            if(lv->ty&&type_base(lv->ty)==lvty){
                if(type_kind(dg->adt)!=TY_ARRAY) direct_global=1;
            }
        }
    }
    rop=rhs->op;
    ra=rhs->a; rb=rhs->b;
    is_bin=0; if(rop==H_BIN) is_bin=1;
    if(direct_local){
        LocVar *tg=&CG.LOC[lv->u.slot];
        int ok=0;
        if(tg){
            if(!tg->spilled&&tg->reg>0&&!type_is_ptr_t(lvty)) ok=1;
        }
        if(ok){
            int fast_int_ok=1, rsame=0, bconst=0;
            if(lvty&&type_is_float_t(lvty)) fast_int_ok=0;
            if(is_bin&&rb&&type_is_float_t(rb->ty)) fast_int_ok=0;
            if(is_bin&&ra&&ra->op==H_LOCAL&&ra->u.slot==lv->u.slot) rsame=1;
            if(is_bin&&rb&&rb->op==H_CONST&&rb->sub!=-1) bconst=1;
            if(rop==H_CONST&&rhs->sub!=-1){
                int rf=0, lf=type_is_float_t(lvty);
                if(rhs->ty) rf=type_is_float_t(rhs->ty);
                if(rhs->ty&&rf!=lf&&!type_is_complex_t(lvty)){
                    int d0=CG.TDN, tmp=tacq();
                    load_imm128(tmp,hr_wide_of(rhs->u.w));
                    { int cv=emit_fcvt_raw(tmp,lf?1:0,d0);
                      if(cv!=tg->reg) emit_ri("ADDI",tg->reg,cv,0); }
                    CG.TDN=0;
                    return tg->reg;
                }
                load_imm128(tg->reg,hr_wide_of(rhs->u.w));
                return tg->reg;
            }
            if(fast_int_ok&&is_bin&&rsame&&bconst){
                long long c;
                int sub=rhs->sub;
                if((sub==H_OP_ADD||sub==H_OP_SUB)&&hr_word_to_ll(rb->u.w,&c)){
                    if(sub==H_OP_SUB) c=-c;
                    if(c>=-1093&&c<=1093){
                        emit_ri("ADDI",tg->reg,tg->reg,(int)c);
                        return tg->reg;
                    }
                }
                if(sub==H_OP_MUL&&hr_word_to_ll(rb->u.w,&c)){
                    if(c!=0&&c!=1&&c!=-1&&mul_chain_cost(c)<=12){
                        int t=tacq();
                        mul_const_into(t,tg->reg,c<0?-c:c);
                        if(c<0) emit_rr("SUB",t,ZERO,t);
                        emit_ri("ADDI",tg->reg,t,0);
                        CG.TDN=0;
                        return tg->reg;
                    }
                }
            }
            if(fast_int_ok&&is_bin&&rsame&&rb){
                int sub=rhs->sub;
                if(sub==H_OP_ADD||sub==H_OP_SUB){
                    int b=hr_emit_expr(rb);
                    emit_rr(sub==H_OP_ADD?"ADD":"SUB",tg->reg,tg->reg,b);
                    CG.TDN=0;
                    return tg->reg;
                }
            }
            if(rop==H_LOCAL){
                LocVar *sv=&CG.LOC[rhs->u.slot];
                int tm=0, arr=0;
                if(sv){
                    int rf=0, lf=0;
                    if(rhs->ty) rf=type_is_float_t(rhs->ty);
                    if(lvty) lf=type_is_float_t(lvty);
                    if(rf!=lf) tm=1;
                    if(type_is_complex_t(lvty)||type_is_complex_t(rhs->ty)) tm=0;
                    if(type_kind(lvty)==TY_PTR||type_kind(lvty)==TY_ARRAY) tm=0;
                    if(sv->adt&&type_kind(sv->adt)==TY_ARRAY) arr=1;
                    if(!tm&&!arr&&!sv->spilled&&sv->reg>0){
                        if(sv->reg!=tg->reg) emit_ri("ADDI",tg->reg,sv->reg,0);
                        return tg->reg;
                    }
                }
            }
        }
    }
    v=hr_emit_expr(rhs);
    d1=CG.TDN;
    {
        Type *rt=rhs->ty;
        int rf=0, lf=0, rsafe;
        if(rt) rf=type_is_float_t(rt);
        if(lvty) lf=type_is_float_t(lvty);
        rsafe=hr_assign_rsafe(rop);
        if(rf!=lf&&lvty&&rsafe){
            int conv=1;
            if(type_is_complex_t(lvty)||type_is_complex_t(rt)) conv=0;
            if(type_kind(lvty)==TY_PTR||type_kind(lvty)==TY_ARRAY) conv=0;
            if(conv){
                if(type_kind(lvty)==TY_BOOL) v=emit_ftruth(v,d1);
                else v=emit_fcvt_raw(v,lf?1:0,d1);
            }
        }
    }
    if(direct_local){
        LocVar *l=&CG.LOC[lv->u.slot];
        if(l->spilled) store_off(v,8,l->off,l->adt);
        else if(l->reg!=v) emit_ri("ADDI",l->reg,v,0);
    } else if(direct_global){
        if(!dg){ fprintf(stderr,"trirv_cc: internal: HIR 赋值全局缺失\n"); exit(1); }
        store_glob(v,dg);
    } else {
        int pa=hr_emit_expr(lv);
        store_mem(v,pa,0,lvty);
    }
    CG.TDN=d1;
    if(lvty&&type_kind(lvty)==TY_BITINT){
        if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI",c,v,0); v=c; }
        bitint_canon_t(lvty,v);
    }
    v=bool_canon_value(lvty,v);
    return v;
}

static int hr_emit_compound_val(HirNode *n){
    /* legacy 自更新通道返回 tg->reg raw（eval_store 11832/11851 实读）——cv0 的
     * `ADDI a1,a0,0` 是外层 store（r=a1 ← x=a0 的值），不是物化。value 纪律 = raw。 */
    return hr_emit_compound_raw(n);
}

/* F3-a-18 SMALL-3：语句位置 ++/-- 的发射，逐条镜像 eval_store 的 N_PREINC/N_POSTINC
 * （局部常驻/落栈、全局、成员三种左值 × 前置/后置；整型步长 1 由 inc_step_add 给出）。 */
/* RFC-M4-03：值位置 ++/-- 的发射器 = 语句位置同一序列 + 结果寄存器返回值
 * （post 各分支结果 = 装载出的旧值 oldv；pre = 自增后的新值 r）。指令序列与
 * 语句位置零差异（hir_dual 片 2a 已证镜像）；语句位置调用点丢弃返回值。 */
static int hr_emit_incdec_val(HirNode *lv, int post, int d){
    /* T0c-2 片 2a：指针 ++/-- 步长按 pointee 缩放（镜像 inc_step_add 的规则——
     * p++ 曾被 X1 生产者错编成 +1 的同一根因面，HIR 发射器侧补齐）；
     * lv->ty 就是左值对象类型（int* 的 type_base = int，es=9）。 */
    if(lv->ty){
        /* 对象类型：H_LOCAL 的 ty 就是对象类型；H_SYM/H_MEMBER 的 ty 是「指向对象的
         * 指针」（hir.h 契约），先剥一层。对象本身是指针才缩放（int 全局 g++ 步长 1、
         * int* 全局 gp++ 步长 9、p->n++ 步长 1、p->p++ 步长 9）。 */
        Type *obj=(lv->op==H_LOCAL)?lv->ty:type_base(lv->ty);
        if(obj&&type_is_ptr_t(obj)){
            Type *et=type_base(obj);
            int es=et?(int)type_size(et):9; if(es<=0) es=9;
            d*=es;
        }
    }
    Type *ty=lv->ty?type_base(lv->ty):NULL;
    if(lv->op==H_LOCAL){
        LocVar *v=&CG.LOC[lv->u.slot];
        if(!v->spilled){
            if(post){
                int oldv=tacq();
                emit_ri("ADDI", oldv, v->reg, 0);
                emit_ri("ADDI", v->reg, v->reg, d);
                return oldv;
            } else {
                int r=tacq();
                emit_ri("ADDI", v->reg, v->reg, d);
                emit_ri("ADDI", r, v->reg, 0);
                return r;
            }
        }
        if(post){
            int oldv=tacq();
            load_off(oldv,8,v->off,v->adt);
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            store_off(r2,8,v->off,v->adt);
            return oldv;
        } else {
            int r=tacq();
            load_off(r,8,v->off,v->adt);
            emit_ri("ADDI", r, r, d);
            store_off(r,8,v->off,v->adt);
            return r;
        }
    }
    if(lv->op==H_SYM){
        Global *g=global_find(lv->u.symref->name);
        if(!g){ fprintf(stderr,"trirv_cc: internal: HIR incdec 全局缺失\n"); exit(1); }
        if(post){
            int oldv=tacq();
            load_glob(oldv,g);
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            store_glob(r2,g);
            return oldv;
        } else {
            int r=tacq();
            load_glob(r,g);
            emit_ri("ADDI", r, r, d);
            store_glob(r,g);
            return r;
        }
    }
    if(lv->op==H_MEMBER){
        int pa=hr_emit_expr(lv);
        if(post){
            int oldv=tacq();
            if(ty) load_mem(oldv,pa,0,ty); else load_mem(oldv,pa,0,slot_int_t());
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            if(ty) store_mem(r2,pa,0,ty); else store_mem(r2,pa,0,slot_int_t());
            return oldv;
        } else {
            int r=tacq();
            if(ty) load_mem(r,pa,0,ty); else load_mem(r,pa,0,slot_int_t());
            emit_ri("ADDI", r, r, d);
            if(ty) store_mem(r,pa,0,ty); else store_mem(r,pa,0,slot_int_t());
            return r;
        }
    }
    if(lv->op==H_INDEX||(lv->op==H_BIN&&lv->sub==-2)){
        int pa=hr_emit_expr(lv);
        if(post){
            int oldv=tacq();
            if(ty) load_mem(oldv,pa,0,ty); else load_mem(oldv,pa,0,slot_int_t());
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            if(ty) store_mem(r2,pa,0,ty); else store_mem(r2,pa,0,slot_int_t());
            return oldv;
        } else {
            int r=tacq();
            if(ty) load_mem(r,pa,0,ty); else load_mem(r,pa,0,slot_int_t());
            emit_ri("ADDI", r, r, d);
            if(ty) store_mem(r,pa,0,ty); else store_mem(r,pa,0,slot_int_t());
            if(ty) bitint_canon_t(ty,r);
            return bool_canon_value(ty,r);
        }
    }
    fprintf(stderr,"trirv_cc: internal: HIR incdec 左值形态未接 op=%d\n",lv->op); exit(1);
    return 0; /* 不可达 */
}

/* 表达式 IR → 机械发射：镜像 eval / eval_leaf / eval_bin 的整数路径。 */
/* T0c-2 片 2b：指针算术的 H_BIN 三分支（镜像 eval_bin，cc.c:11627-11680）——
 * 恰一侧指针的 ± 按元素大小缩放（静态 es 走 load_imm(SCRATCH,es)+MUL；缩放结果
 * 不落基址寄存器的临时规则同源），ptr-ptr 的 - 先 SUB 后 DIV。a/b 已求值、d0 为
 * 进入 hr_emit_expr 时的 TDN 水位；不适用返回 -1，适用返回目的寄存器。
 * （T-M3-03 函数边界拆分：hr_emit_expr 500 行棘轮，发射顺序不变。） */
static int hirl_is_rec(Type *adt);

/* S18：浮点节点发射助手——逐条镜像 legacy 的 float 分支（eval_bin / eval_cast /
 * eval_leaf N_UN / N_RETURN），复用既有 F 指令包装与临时水位；不另写一套算法。 */
static int hr_is_implicit_i2f(HirNode *x){
    return x&&x->op==H_CONV&&x->sub==H_CONV_I2F&&x->u.slot==2;
}
static int hr_emit_fun(HirNode *n){
    int a=hr_emit_expr(n->a);
    int d=dstof(a);                       /* 同 eval_leaf N_UN：先取得可写目标槽 */
    if(n->sub==H_OP_NEG){
        d=emit_fneg_raw(a,CG.TDN);        /* TF45 符号 trit 翻转，保 -0.0 */
        return d;
    }
    fprintf(stderr,"trirv_cc: internal: HIR 未知浮点一元 op=%d\n",n->sub);
    exit(1);
}
static int hr_emit_fbin(HirNode *n){
    int d0=CG.TDN;
    int li=hr_is_implicit_i2f(n->a), ri=hr_is_implicit_i2f(n->b);
    int a=hr_emit_expr(li?n->a->a:n->a);
    int b=hr_emit_expr(ri?n->b->a:n->b);
    int ra=a, rb=b, fa, fb, so, d;
    /* 镜像 eval_bin 混合转换：两操作数先求值，整数侧在 d0+2 转 raw */
    if(li) ra=emit_fcvt_raw(a,1,d0+2);
    else if(ri) rb=emit_fcvt_raw(b,1,d0+2);
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F arithmetic without raw-move slot\n"); exit(2); }
    fa=facq(); fb=facq();
    if(fa<0||fb<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F arithmetic > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    so=CG.FSPILL_OFF+(fa-TRV_FVAL_BASE)*9;
    store_off(ra,8,so,slot_int_t());
    if(emit_flw_v("FLW",fa,8,so)!=0){ fprintf(stderr,"internal: FLW lhs failed\n"); exit(2); }
    store_off(rb,8,so,slot_int_t());
    if(emit_flw_v("FLW",fb,8,so)!=0){ fprintf(stderr,"internal: FLW rhs failed\n"); exit(2); }
    { const char *fop = n->sub==H_OP_ADD?"FADD":n->sub==H_OP_SUB?"FSUB":
                        n->sub==H_OP_MUL?"FMUL":n->sub==H_OP_DIV?"FDIV":NULL;
      if(!fop){ fprintf(stderr,"trirv_cc: internal: HIR 浮点二元未知 op=%d\n",n->sub); exit(1); }
      if(emit_farith_v(fop,fa,fa,fb)!=0){ fprintf(stderr,"internal: F arithmetic emit failed\n"); exit(2); } }
    if(emit_fsw_v("FSW",fa,8,so)!=0){ fprintf(stderr,"internal: FSW result failed\n"); exit(2); }
    d=CG.TPOOL[d0];
    load_off(d,8,so,slot_int_t());
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}
static int hr_emit_fcmp(HirNode *n){
    int d0=CG.TDN;
    int li=hr_is_implicit_i2f(n->a), ri=hr_is_implicit_i2f(n->b);
    int a=hr_emit_expr(li?n->a->a:n->a);
    int b=hr_emit_expr(ri?n->b->a:n->b);
    int ra=a, rb=b, fa, fb, so, d, swap=0, negate=0;
    const char *fop;
    if(li) ra=emit_fcvt_raw(a,1,d0+2);
    else if(ri) rb=emit_fcvt_raw(b,1,d0+2);
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F comparison without raw-move slot\n"); exit(2); }
    fa=facq(); fb=facq();
    if(fa<0||fb<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F comparison > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    so=CG.FSPILL_OFF+(fa-TRV_FVAL_BASE)*9;
    store_off(ra,8,so,slot_int_t());
    if(emit_flw_v("FLW",fa,8,so)!=0){ fprintf(stderr,"internal: FLW cmp lhs failed\n"); exit(2); }
    store_off(rb,8,so,slot_int_t());
    if(emit_flw_v("FLW",fb,8,so)!=0){ fprintf(stderr,"internal: FLW cmp rhs failed\n"); exit(2); }
    switch(n->sub){
    case H_CMP_LT: fop="FLT"; break;
    case H_CMP_GT: fop="FLT"; swap=1; break;
    case H_CMP_LE: fop="FLE"; break;
    case H_CMP_GE: fop="FLE"; swap=1; break;
    case H_CMP_EQ: fop="FEQ"; break;
    default:       fop="FEQ"; negate=1; break;   /* H_CMP_NE */
    }
    d=CG.TPOOL[d0];
    if(emit_fcmp_v(fop,d,swap?fb:fa,swap?fa:fb)!=0){ fprintf(stderr,"internal: F compare emit failed\n"); exit(2); }
    if(negate) emit_ri("SLTIU",d,d,1);
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}
static int hr_ret_conv_needed(HirNode *a){
    if(!a||!a->ty||!CG.FUNC_RET_ADT||CG.FUNC_RET_BOOL) return 0;
    return type_is_float_t(a->ty)!=type_is_float_t(CG.FUNC_RET_ADT);
}

/* 聚合体 ABI 批 A：sret 函数的聚合返回——寄存器序镜像 legacy N_RETURN 第一分支：tacq#1 =
 * 缓冲（__sretptr 的值），tacq#2 = 源地址（旧路径 addr_of(expr)），copy_words(缓冲←源)，
 * a0 = 缓冲。源地址三种形态：H_LOCAL（局部聚合槽 = 首地址）；H_CALL（聚合返回的调用 =
 * 被调方写入的暂存缓冲地址——不开 A0_DIRECT，结果拷进临时；活跃的缓冲指针临时由调用序列
 * 经跨调用区保存/恢复）；H_MEMBER（W2.2-S11：聚合体成员值 = H_MEMBER 地址，镜像
 * addr_of(N_MEMBER)）。
 * DEF-HIR-RET-SRET-CALL-01（2026-12-20）：此前调用形态落进「调用直接 return」分支，直返被调方
 * 缓冲（已死帧）的 a0，本函数从未往调用方给的返回缓冲写——与旧路径 ABI 不自洽、字节不同。
 * 返回 1 = 已处理（聚合返回）；0 = 非聚合 / 形态未接（调用方走标量路径）。
 * （T-M3-03 边界拆分：hr_emit_expr 500 行棘轮。） */
static int hr_emit_sret_ret(HirNode *a){
    if(!(CG.FUNC_SRET && a->ty && hirl_is_rec(a->ty))) return 0;
    if(a->op != H_LOCAL && a->op != H_CALL && a->op != H_MEMBER) return 0;
    {
        int bp = tacq();
        int r;
        load_off(bp, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t());
        r = hr_emit_expr(a);
        copy_words(bp, r, CG.FUNC_RET_BYTES);
        emit_ri("ADDI",10,bp,0);
    }
    return 1;
}

/* 标量返回的窄化/归一/落 a0（gen_stmt N_RETURN 尾段同形；T-M3-03 边界拆分：
 * hr_emit_expr 500 行棘轮）。S18：补返值整浮转换与浮点→_Bool 的 emit_ftruth，
 * 次序逐条镜像 legacy N_RETURN（ret_conv → 窄化 → bool 真值 → bool 归一 → a0）。 */
static void hr_emit_ret_narrow(HirNode *a, int r){
    Type *at=a?a->ty:NULL;
    if(hr_ret_conv_needed(a))
        r=emit_fcvt_raw(r,type_is_float_t(CG.FUNC_RET_ADT),CG.TDN);
    if(ret_narrow_needed()){
        int rk=type_kind(CG.FUNC_RET_ADT);
        if(rk==TY_CHAR||rk==TY_TBOOL) mod_floor_imm(r,243);
    }
    if(CG.FUNC_RET_BOOL&&at&&type_is_float_t(at))
        r=emit_ftruth(r,CG.TDN);
    if(CG.FUNC_RET_BOOL) r=bool_canon_value(type_basic(CX.types,TY_BOOL),r);
    if(r!=10) emit_ri("ADDI",10,r,0);
}

static int hr_emit_ptrarith(HirNode *n, int a, int b, int d0){
    Type *lt=n->a?n->a->ty:NULL, *rt=n->b?n->b->ty:NULL;
    int lptr=hir_ptr_arith(lt), rptr=hir_ptr_arith(rt);
    /* DEF-HIR-ICMP-PTRGT-01（2026-12-21）：sub 只在 BIN 节点上是 HirBinOp，ICMP 的是 HirCmpOp——
     * H_CMP_GT 与 H_OP_SUB 同值、H_CMP_LE 与 H_OP_ADD 同值；两个指针的 p > q 作值时曾按指针差发射。 */
    if(n->op!=H_BIN) return -1;
    if(!((n->sub==H_OP_ADD||n->sub==H_OP_SUB)&&(lptr!=rptr))
       &&!(n->sub==H_OP_SUB&&lptr&&rptr)) return -1;
    if((n->sub==H_OP_ADD||n->sub==H_OP_SUB)&&(lptr!=rptr)){
        int base=lptr?a:b, idx=lptr?b:a;
        Type *pt=lptr?lt:rt;
        Type *et=type_base(pt);
        int es=et?(int)type_size(et):9; if(es<=0) es=9;
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        int t=idx;      /* DEF-HIR-LOOPIDX-SUM-01（2026-12-20）：元素大小为 1 时没有乘法块，t 就是下标寄存器
                           （此前停在 d——镜像 eval_bin 的通用尾 ADD d,a,b；单条指令读 base 与 idx、写 d，
                           d 与二者重合也无妨）。 */
        if(es!=1){
            load_imm(SCRATCH,es);
            if(in_tpool(idx)) t=idx;
            else t=(d==base)?tacq():d;
            emit_rr("MUL", t, idx, SCRATCH);
        }
        if(lptr) emit_rr(n->sub==H_OP_ADD?"ADD":"SUB", d, base, t);
        else emit_rr("ADD", d, t, base);
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
        CG.TDN=d0+1;
        return d;
    }
    {
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        emit_rr("SUB", d, a, b);
        { Type *et=type_base(lt); int es=et?(int)type_size(et):9; if(es<=0) es=9;
          if(es!=1){ load_imm(SCRATCH,es); emit_rr("DIV", d, d, SCRATCH); } }
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
        CG.TDN=d0+1;
        return d;
    }
}

/* T-M3-03 函数边界拆分（test66 批）：H_S_STORE 语句发射整体迁出 hr_emit_expr
 * （棘轮 509 → ≤500）；块体逐行原样搬移，发射顺序不变。 */
static int hr_emit_store_stmt(HirNode *n){
    if(n->sub==2){
        int r, tb=CG.INIT_TDN_BASE;
        CG.TDN=tb; r=hr_emit_expr(n->b);
        store_off(r,8,n->u.slot,n->ty);
        CG.TDN=tb;
        return 0;
    }
    if(n->sub==3){
        LocVar *v=&CG.LOC[n->a->u.slot];
        int i, sz=(int)type_size(v->adt);
        CG.TDN=0;
        for(i=0;i<sz;i++) store_off(0,8,v->off+i,slot_char_t());
        CG.TDN=0;
        return 0;
    }
    if(n->sub==4){
        Type *arr=n->ty, *el=arr;
        int es, cap, ncopy, sa, ch, b;
        while(el&&type_kind(el)==TY_ARRAY) el=type_base(el);
        es=el?(int)type_size(el):1; if(es<=0) es=1;
        cap=arr?(int)type_size(arr)/es:0;
        ncopy=(int)n->quals; if(ncopy>cap) ncopy=cap;
        CG.TDN=CG.INIT_TDN_BASE;
        sa=tacq();
        emit_ri_sym("ADDI",sa,ZERO,n->b->u.symref->name);
        for(b=0;b<ncopy;b++){
            ch=tacq();
            emit_ldst("LB",ch,b,sa);
            store_off(ch,8,n->u.slot+b,slot_char_t());
        }
        CG.TDN=0;
        for(b=ncopy;b<cap;b++) store_off(0,8,n->u.slot+b,slot_char_t());
        return 0;
    }
    if(n->sub==5){
        int r, dst, tb=CG.INIT_TDN_BASE;
        CG.TDN=tb;
        r=hr_emit_expr(n->b);
        dst=tacq();
        addr_add_off(dst,8,n->u.slot);
        copy_words(dst,r,(long long)type_size(n->ty));
        CG.TDN=tb;
        return 0;
    }
    if(n->sub!=1&&n->a->op==H_SYM){
        /* 全局左值：镜像 store_glob——ADDI SCRATCH, ZERO, g 后 store_mem（地址用 SCRATCH，
         * 不占临时池，与旧路径逐字节一致）；_Bool 左值镜像 eval_store 末尾的归一。 */
        int v=hr_emit_expr(n->b);
        Type *sty=n->a->ty?type_base(n->a->ty):NULL;
        emit_ri_sym("ADDI",SCRATCH,ZERO,n->a->u.symref->name);
        store_mem(v,SCRATCH,0,sty?sty:slot_int_t());
        if(!n->c) bool_canon_value(sty,v);
        CG.TDN=0;
        return 0;
    }
    if(n->a->op!=H_LOCAL||n->sub==1){
        /* 成员左值：镜像 eval_store 的 N_INDEX/N_MEMBER 分支——先求值、再取地址、存完释放
         * 地址临时（CG.TDN=d1）；地址序列 = rwcopy(基址) + addr_add_off(成员偏移)。 */
        int v=hr_emit_expr(n->b);
        int d1=CG.TDN;
        int pa=hr_emit_expr(n->a);
        Type *sty=n->a->ty?type_base(n->a->ty):NULL;
        store_mem(v,pa,0,sty?sty:slot_int_t());
        CG.TDN=d1;                              /* 先丢地址临时再归一（与 eval_store 同序） */
        if(!n->c) bool_canon_value(sty,v);      /* 赋值语句：镜像 eval_store 的 _Bool 归一；声明初始化不做 */
        return 0;
    }
    {
        LocVar *v=&CG.LOC[n->a->u.slot];
        CG.TDN=0;
        /* DEF-HIR-LOCALCST-01（2026-12-18）：常量直写捷径的双口径——decl-init（n->c 标记）
         * legacy 直写不分类型（gen_stmt 的 N_DECL init：load_imm128 直落目标寄存器）；
         * 赋值则指针目标走通用两步（fast_int_ok 不含指针：prev=0 物化+拷贝）。
         * libc_whitebox 的 prev=0 与 hir_dual 的 int *q=0 两例分别钉住两侧。 */
        if(!v->spilled&&n->b->op==H_CONST&&n->b->sub!=-1
           &&(n->c||!(v->adt&&type_is_ptr_t(v->adt)))){ load_imm128(v->reg,hr_wide_of(n->b->u.w)); return 0; }
        if(v->spilled&&n->b->op==H_CONST&&n->b->sub!=-1){          /* 有调用时局部强制落栈：镜像通用初始化路径 */
            int r=hr_emit_const(hr_wide_of(n->b->u.w));
            store_off(r,8,v->off,v->adt);
            if(!n->c) bool_canon_value(v->adt,r);
            CG.TDN=0;
            return 0;
        }
        /* DEF-HIR-LOCALCST-01 同族：x=x±… 捷径只对非指针目标——legacy 的 fast_int_ok
         * 不含指针（指针目标走通用 eval_bin 的缩放分支），HIR 捷径曾对指针直发裸 ADD。 */
        if(!v->spilled&&!(v->adt&&type_is_ptr_t(v->adt))&&n->b->op==H_BIN
           && (n->b->sub==H_OP_ADD||n->b->sub==H_OP_SUB)
           && n->b->a->op==H_LOCAL&&n->b->a->u.slot==n->a->u.slot){
            HirNode *rhs=n->b->b;               /* 镜像 eval_store 的 x=x±c / x=x±y 捷径 */
            if(rhs->op==H_BIN&&hr_is_compound_sub(rhs->sub)){
                /* test66 小批：复合 rhs（s += (k+=10)）——raw 更新内层后就地 ADD 外层（cv2） */
                int kb=hr_emit_compound_raw(rhs);
                emit_rr(hr_bin_insn(n->b->sub),v->reg,v->reg,kb);
                CG.TDN=0;
                return 0;
            }
            if(rhs->op==H_CONST&&rhs->sub!=-1){
                long long c=(long long)hr_wide_of(rhs->u.w);
                if(n->b->sub==H_OP_SUB) c=-c;
                if(c>=-1093&&c<=1093){ emit_ri("ADDI",v->reg,v->reg,(int)c); return 0; }
                /* DEF-HIR-BIGADD-01（③，2026-12-18）：越界常量镜像旧路径 x=x op y 的原地加
                 * ——常量池装载 + 就地 ADD/SUB；此前掉通用存储路径（重复求 x + 结果回拷，
                 * 多一至两条 ADDI）。判据侧同步放行（hir_self_update_ok 去 |c|≤1093 界）。 */
                { int b=hr_emit_const(hr_wide_of(rhs->u.w));
                  emit_rr(hr_bin_insn(n->b->sub),v->reg,v->reg,b);
                  CG.TDN=0;
                  return 0; }
            } else {
                int b=hr_emit_expr(rhs);
                emit_rr(hr_bin_insn(n->b->sub),v->reg,v->reg,b);
                CG.TDN=0;
                return 0;
            }
        }
        {   /* 通用存储：镜像 N_DECL/N_ASSIGN 的通用路径（求值→落寄存器或槽） */
            int r;
            CG.TDN=0;
            r=hr_emit_expr(n->b);
            /* 聚合体 ABI 批 B：聚合目标 = 从源地址整块拷贝（12790 同形——decl-init
               `struct P p = mk(5)` 的调用结果寄存器里是缓冲地址）。 */
            if(v->adt&&hirl_is_rec(v->adt)){
                int dst=tacq();
                addr_add_off(dst,8,v->off);
                copy_words(dst,r,(long long)type_size(v->adt));
            }
            else if(v->spilled) store_off(r,8,v->off,v->adt);
            else if(v->reg!=r) emit_ri("ADDI",v->reg,r,0);
            if(v->spilled&&!n->c) bool_canon_value(v->adt,r);
            CG.TDN=0;
            return 0;
        }
    }
}

static int hr_emit_expr(HirNode *n){
    if(!n){ fprintf(stderr,"trirv_cc: internal: HIR null expr\n"); exit(1); }
    if(n->op==H_CONST){
        if(n->sub==-1){ int r=tacq(); load_imm128(r,hr_wide_of(n->u.w)); return r; }  /* sizeof 折叠：不走常量缓存 */
        return hr_emit_const(hr_wide_of(n->u.w));
    }
    if(n->op==H_INCDEC){
        /* RFC-M4-03：值位置 ++/--——发射序列与语句位置同一套（hr_emit_incdec_val），
         * 结果 = 后置旧值 / 前置新值。 */
        return hr_emit_incdec_val(n->a, n->sub==2, n->u.slot);
    }
    if(n->op==H_UN){
        int a=hr_emit_expr(n->a);
        int d=dstof(a);                            /* 一元不原地改写操作数（同 eval_leaf） */
        if(n->sub==H_OP_NEG) emit_rr("SUB", d, ZERO, a);
        else if(n->sub==H_OP_LNOT) emit_ri("SLTIU", d, a, 1);
        else if(n->sub==H_OP_NOT) emit_rr1("TNOT", d, a);
        else { fprintf(stderr,"trirv_cc: internal: HIR 未知一元 op=%d\n",n->sub); exit(1); }
        return d;
    }
    if(n->op==H_FUN) return hr_emit_fun(n);
    if(n->op==H_FBIN) return hr_emit_fbin(n);
    if(n->op==H_FCMP) return hr_emit_fcmp(n);
    if(n->op==H_LOCAL){
        LocVar *v=&CG.LOC[n->u.slot];
        if(v->spilled){
            /* 聚合体 ABI 批 A：聚合槽值语境 = 首地址（镜像 legacy 11184/11208）。 */
            if(v->adt&&hirl_is_rec(v->adt)){ int d=tacq(); addr_add_off(d,8,v->off); return d; }
            int d=tacq(); load_off(d,8,v->off,v->adt); return d;
        }
        return v->reg;
    }
    if(n->op==H_FRAME){
        /* &局部变量：镜像 addr_of 的 N_VAR 落栈分支——tacq 后 addr_add_off(r, s0, off)。
         * 契约里 H_FRAME 的 slot 是帧槽号；当前尚无帧槽表，槽号即 CG.LOC 下标（同 H_LOCAL）。 */
        LocVar *v=&CG.LOC[n->u.slot];
        int r=tacq();
        addr_add_off(r,8,v->off);
        return r;
    }
    if(n->op==H_CALL){
        HirCall *c=n->u.call;
        int indirect=(n->sub==1);
        const char *name=(n->a&&n->a->op==H_SYM&&n->a->u.symref)?n->a->u.symref->name:NULL;
        int d0=CG.TDN, i, a0ix=-1, r;
        int direct_here=CG.A0_DIRECT;
        if(!c||(!indirect&&!name)){ fprintf(stderr,"trirv_cc: internal: HIR 调用缺被调名\n"); exit(1); }
        int sn=indirect?-1:syscall_no(name);
        /* W2.2-S4：变参被调方强制慢路径（镜像 eval_call 的 fast 判据里的「非变参」一条）——被调方从参数块
         * 读定参、va_start 读参数块基址（t6），实参必须整块暂存后再装载。 */
        int nreg=8-(c->sret_buf?1:0);          /* 寄存器窗口：sret 占 a0（镜像 eval_call 的 abase） */
        int fast=(!indirect)&&(sn<0)&&!(name&&fn_is_variadic(name))&&c->nargs<=nreg;
        /* 聚合体 ABI 批 B：聚合实参强制慢路径（12105 同形：struct 实参必须传地址）；
           sret 不强制——全标量实参走 fast（legacy 12107 无 sret 排除，缓冲单条直达 a0）。 */
        for(i=0;i<c->nargs&&fast;i++)
            if(c->args[i]->op!=H_CONST||c->args[i]->sub==-1){
                if(c->args[i]->op!=H_LOCAL) fast=0;
                else { LocVar *av=&CG.LOC[c->args[i]->u.slot];
                       if(av->adt&&hirl_is_rec(av->adt)) fast=0; }
            }
        CG.A0_DIRECT=0;
        for(i=0;i<d0;i++) store_off(CG.TPOOL[i],8,CG.CSAVE_OFF+i*9,slot_int_t());
        if(fast){
            for(i=0;i<c->nargs;i++){
                HirNode *a=c->args[i];
                if(a->op==H_CONST){ load_imm128(10+(c->sret_buf?1:0)+i,hr_wide_of(a->u.w)); continue; }
                if(a->op==H_LOCAL){
                    LocVar *v=&CG.LOC[a->u.slot];
                    if(!v->spilled&&v->reg>0){ if(v->reg!=10+(c->sret_buf?1:0)+i) emit_ri("ADDI",10+(c->sret_buf?1:0)+i,v->reg,0); }
                    else load_off(10+(c->sret_buf?1:0)+i,8,v->off,v->adt);
                    continue;
                }
            }
            /* sret 缓冲单条直达 a0（12151 同形：addr_add_off(10, 8, SRET_BASE+off)） */
            if(c->sret_buf) addr_add_off(10, 8, CG.LOC[c->sret_buf->u.slot].off);
            emit_jal(RA,name);
        } else {
            /* F3-a 第十二片：慢路径——镜像 eval_call 的 else 分支。每个实参在 d0 水位下求值后
             * 写进本调用深度的暂存块（ARG_OFF + argblk*ARG_SZ；F3-a-17 起表达式位置的调用
             * 允许嵌套，深度由 CG.HIR_CALL_DEPTH 按发射期嵌套计数镜像 NodeCallExt.argblk），
             * 再统一 load_off 进 a0.. 寄存器发 JAL。 */
            int arg_stage=CG.ARG_OFF + CG.HIR_CALL_DEPTH*CG.ARG_SZ;
            CG.HIR_CALL_DEPTH++;
            for(i=0;i<c->nargs;i++){
                int r;
                CG.TDN=d0;
                r=hr_emit_expr(c->args[i]);
                store_off(r,8,arg_stage+i*9,slot_int_t());
                CG.TDN=d0;
            }
            CG.HIR_CALL_DEPTH--;
            if((sn<0)&&(indirect||(name&&fn_is_variadic(name))||c->nargs>nreg)) addr_add_off(T6,8,arg_stage);      /* 镜像 eval_call 的 need_block（间接/变参/>窗口） */
            for(i=0;i<c->nargs&&i<nreg;i++) load_off(10+(c->sret_buf?1:0)+i,8,arg_stage+i*9,slot_int_t());
            /* 聚合体 ABI 批 B：sret 缓冲单条直达 a0——次序镜像 legacy 12209：实参装载
               之后才发 a0（此前放在装载前，type_whitebox 的 arena_mark 双轨差一序）。 */
            if(c->sret_buf) addr_add_off(10, 8, CG.LOC[c->sret_buf->u.slot].off);
            if(indirect){
                /* F3-a-19 SMALL-4：被调地址在实参装载后求值（镜像 call_target_reg）；t6 被参数
                 * 块基址占用时先挪走再重建（与 eval_call 同序）。 */
                int tr=hr_emit_expr(n->a);
                if(tr==T6){ int t2=tacq(); emit_ri("ADDI",t2,T6,0); addr_add_off(T6,8,arg_stage); tr=t2; }
                emit_jalr0(RA,tr);
            } else if(sn>=0){ load_imm(A7,sn); emit0("ECALL"); }   /* 镜像 eval_call：syscall 固定慢路径 + ECALL */
            else emit_jal(RA,name);
        }
        CG.A0_DIRECT=direct_here;
        for(i=0;i<d0;i++) if(CG.TPOOL[i]==10){ a0ix=i; break; }
        for(i=0;i<d0;i++) if(i!=a0ix) load_off(CG.TPOOL[i],8,CG.CSAVE_OFF+i*9,slot_int_t());
        r=tacq();
        if(!CG.A0_DIRECT) emit_ri("ADDI",r,10,0);
        if(a0ix>=0&&!CG.A0_DIRECT) load_off(10,8,CG.CSAVE_OFF+a0ix*9,slot_int_t());
        return r;
    }
    if(n->op==H_S_SEQ){
        if(n->a){ CG.TDN=0; hr_emit_expr(n->a); CG.TDN=0; }
        if(n->b){ hr_emit_expr(n->b); CG.TDN=0; }
        return 0;
    }
    if(n->op==H_S_EVAL){
        CG.TDN=0;
        if(n->a&&(n->a->op==H_LOCAL||n->a->op==H_SYM||n->a->op==H_MEMBER
                  ||n->a->op==H_INDEX||(n->a->op==H_BIN&&n->a->sub==-2))
           &&(n->sub==1||n->sub==2)){
            (void)hr_emit_incdec_val(n->a,n->sub==2,n->u.slot);   /* F3-a-18 SMALL-3：语句位置 ++/-- */
            CG.TDN=0;
            return 0;
        }
        hr_emit_expr(n->a);
        CG.TDN=0;
        return 0;
    }
    if(n->op==H_S_SWITCH){
        int cv=hr_emit_expr(n->a), cbase=CG.TDN, hasdef=0;
        int ncase=hr_sw_walk(n->b,0,0,NULL,0,0,NULL,&hasdef);
        char *end=newlbl("swend"), *deflbl=hasdef?newlbl("swdef"):NULL;
        char **clbl=malloc(sizeof(char*)*(size_t)(ncase?ncase:1));
        if(!clbl){ fprintf(stderr,"trirv_cc: out of memory（switch）\n"); exit(125); }
        hr_sw_walk(n->b,1,0,clbl,0,0,deflbl,&hasdef);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end;
        CG.LOOPCONT[CG.NLOOP]=(CG.NLOOP>0)?CG.LOOPCONT[CG.NLOOP-1]:NULL;
        CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        hr_sw_walk(n->b,2,cv,clbl,0,cbase,deflbl,&hasdef);
        emit_jal(ZERO,deflbl?deflbl:end);
        CG.TDN=0;
        hr_sw_walk(n->b,3,0,clbl,0,0,deflbl,&hasdef);
        lbl(end); CG.NLOOP--;
        free(clbl);
        return 0;
    }
    if(n->op==H_S_IF){
        if(!n->c){                              /* 镜像 gen_stmt N_IF 无 else 分支 */
            char *end=newlbl("endif");
            hr_brfalse(n->a,end);
            hr_emit_expr(n->b);
            CG.TDN=0;
            lbl(end);
        } else {
            char *els=newlbl("else"), *end=newlbl("endif");
            hr_brfalse(n->a,els);
            hr_emit_expr(n->b);
            CG.TDN=0;
            emit_jal(ZERO,end);
            lbl(els);
            hr_emit_expr(n->c);
            CG.TDN=0;
            lbl(end);
        }
        return 0;
    }
    if(n->op==H_S_LOOP){
        if(n->sub==H_LOOP_WHILE&&n->c){        /* for 形态：镜像 gen_stmt 的 N_FOR */
            /* DEF-FOR-ALIGN-01：旧路径 N_FOR 的标签顺序与落点——start、cont、end 依次分配，
             * 体发完落在空的 cont 标签上，step 在 cont 之后、回跳之前。少发 cont 标签，
             * 两轨的标签编号（LBLBASE）与后续 _L 号就整体错一位。 */
            char *start=newlbl("for"), *cont=newlbl("cont"), *end=newlbl("end");
            lbl(start);
            if(n->a) hr_brfalse(n->a,end);
            GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*);
            GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
            GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
            CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
            hr_emit_expr(n->b);
            lbl(cont);
            CG.TDN=0;
            hr_emit_expr(n->c);
            CG.NLOOP--;
            emit_jal(ZERO,start);
            lbl(end);
            CG.TDN=0;
            return 0;
        }
        if(n->sub==H_LOOP_WHILE){               /* 镜像 gen_stmt N_WHILE */
            char *start=newlbl("while"), *end=newlbl("end");
            lbl(start);
            if(n->a) hr_brfalse(n->a,end);
            GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*);
            GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
            GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
            CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=start;
            CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
            hr_emit_expr(n->b);
            CG.NLOOP--;
            emit_jal(ZERO,start);
            lbl(end);
        } else {                                /* 镜像 gen_stmt N_DOWHILE */
            char *start=newlbl("do"), *cont=newlbl("cont"), *end=newlbl("end");
            lbl(start);
            GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*);
            GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
            GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
            CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont;
            CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
            hr_emit_expr(n->b);
            CG.NLOOP--;
            lbl(cont);
            hr_brtrue(n->a,start);
            lbl(end);
        }
        return 0;
    }
    if(n->op==H_S_BREAK||n->op==H_S_CONTINUE){
        int isbr=(n->op==H_S_BREAK);
        if(isbr){ if(CG.NLOOP<=0){ fprintf(stderr,"break outside loop\n"); exit(1); } }
        else if(CG.NLOOP<=0||!CG.LOOPCONT[CG.NLOOP-1]){ fprintf(stderr,"continue outside loop\n"); exit(1); }
        for(int i=CG.NBLK-1;i>=CG.LOOPBLK[CG.NLOOP-1];i--)
            if(CG.BLKMARK[i]){ LocVar*m=CG.BLKMARK[i]; int r=tacq();
                load_off(r,8,m->off,slot_int_t()); emit_ri("ADDI", SP, r, 0); CG.TDN=0; break; }
        emit_jal(ZERO, isbr?CG.LOOPEND[CG.NLOOP-1]:CG.LOOPCONT[CG.NLOOP-1]);
        return 0;
    }
    if(n->op==H_S_COPY){
        /* ABI-1a：聚合体整块拷贝——镜像 eval_store 的 type_is_rec_t 分支：
         * dst=addr_of(lv)、src=addr_of(rhs)、逐字 LW/SCRATCH/SW/SCRATCH、tacq 结果位
         * 并（dst!=r 时）ADDI r,dst,0（语句结果丢弃，但指令序列必须一致）。 */
        int dst=hr_emit_expr(n->a);
        int src=hr_emit_expr(n->b);
        Type *ct=n->a&&n->a->ty?type_base(n->a->ty):NULL;
        int sz=ct?(int)type_size(ct):0; if(sz<0) sz=0;
        copy_words(dst,src,sz);
        { int r=tacq();
          if(dst!=r) emit_ri("ADDI",r,dst,0); }
        CG.TDN=0;
        return 0;
    }
    if(n->op==H_S_STORE) return hr_emit_store_stmt(n);   /* T-M3-03 拆分：块体见 hr_emit_store_stmt */
    if(n->op==H_S_RETURN){
        int r;
        CG.TDN=0;
        /* 镜像 gen_stmt 的 N_RETURN 分支序：① sret 函数的聚合返回（局部聚合 / 聚合返回的调用）
         * 先于「调用直接 return」；② call 分支要求 !ret_narrow_needed()（char/__tbool 返回不走
         * A0_DIRECT）；③ 非 call 分支做返回窄化（char/__tbool mod 243）与 _Bool 归一。 */
        if(n->a && hr_emit_sret_ret(n->a)){
            CG.TDN=0;
        } else if(n->a&&n->a->op==H_CALL&&!ret_narrow_needed()&&!hr_ret_conv_needed(n->a)){
            CG.A0_DIRECT=!CG.FUNC_RET_BOOL;
            hr_emit_expr(n->a);
            CG.A0_DIRECT=0;
        } else if(n->a){
            r = hr_emit_expr(n->a);
            hr_emit_ret_narrow(n->a,r);
        } else emit_ri("ADDI",10,ZERO,0);       /* 无值返回（void 函数）：镜像旧路径的 else 分支 */
        CG.TDN=0;
        if(CG.FUNC_EPILOGUE) emit_jal(ZERO, CG.FUNC_EPILOGUE);
        else emit_jalr0(ZERO,RA);
        return 0;
    }
    if(n->op==H_SYM){
        int r=tacq();
        emit_ri_sym("ADDI", r, ZERO, n->u.symref->name);
        return r;
    }
    if(n->op==H_LOAD){
        if(n->a&&n->a->op==H_SYM){                     /* 全局标量：镜像 load_glob */
            int d=tacq();
            emit_ri_sym("ADDI", SCRATCH, ZERO, n->a->u.symref->name);
            load_mem(d,SCRATCH,0,n->ty);
            return d;
        }
        {
            int a=hr_emit_expr(n->a);
            int d=dstof(a);
            load_mem(d,a,0,n->ty);
            return d;
        }
    }
    if(n->op==H_INDEX){
        Type *et=n->ty?type_base(n->ty):NULL;
        int base=rwcopy(hr_emit_expr(n->a));   /* F3-a-27：常量基址（s 系寄存器）不能就地累加 */
        int dbase=CG.TDN;
        int idx=hr_emit_expr(n->b);
        int es=et?(int)type_size(et):9;
        if(es<=0) es=9;
        if(es!=1){
            load_imm(SCRATCH,es);
            if(in_tpool(idx)) emit_rr("MUL", idx, idx, SCRATCH);
            else { int t=tacq(); emit_rr("MUL", t, idx, SCRATCH); idx=t; }
        }
        emit_rr("ADD", base, base, idx);
        CG.TDN=dbase;
        return base;
    }
    if(n->op==H_MEMBER){
        int base=rwcopy(hr_emit_expr(n->a));
        int off=n->u.slot;
        if(off) addr_add_off(base,base,off);
        return base;
    }
    if(n->op==H_CONV){
        Type *to=n->ty;
        TypeKind tk=to?type_kind(to):TY_ERROR;
        int marker=n->u.slot;
        int d0=CG.TDN;
        int a=hr_emit_expr(n->a);
        int td=(marker==1)?CG.TDN:d0;   /* slot=1：legacy 调用/声明通用路径在求值后取水位 */
        if(n->sub==H_CONV_NONE||n->sub==H_CONV_EXT) return a;   /* 同宽/加宽：只换类型 */
        if(n->sub==H_CONV_TRUNC&&(tk==TY_CHAR||tk==TY_TBOOL)){
            if(n->a&&n->a->ty&&type_is_float_t(n->a->ty))
                a=emit_fcvt_raw(a,0,td);
            { int d=dstof(a);
              if(d!=a) emit_ri("ADDI",d,a,0);
              mod_floor_imm(d,243);
              return d; }
        }
        if(n->sub==H_CONV_TRUNC||n->sub==H_CONV_PTRINT){
            /* 旧路径 eval_cast 的默认分支：标量都是 45-trit 字，除 char/__tbool 外不做窄化
             * （schar/uchar/short… 恒等）；F3-a-28：指针↔整数转换同宽搬运（仅换类型）。 */
            return a;
        }
        if(n->sub==H_CONV_I2F||n->sub==H_CONV_F2I)
            return emit_fcvt_raw(a,n->sub==H_CONV_I2F?1:0,td);
        if(n->sub==H_CONV_TRUTH){
            /* S18：浮点源走 FEQ(a,+0.0) 取反（_Bool/-0.0 语义），整数源走既有非零归一。 */
            if(n->a&&n->a->ty&&type_is_float_t(n->a->ty))
                return emit_ftruth(a,td);
            if(tk==TY_TBOOL){
                int d=dstof(a);
                if(d!=a) emit_ri("ADDI",d,a,0);
                mod_floor_imm(d,243);
                return d;
            }
            return bool_canon_value(to,a);
        }
        fprintf(stderr,"trirv_cc: internal: HIR 双轨未接转换 kind=%d tk=%d\n",n->sub,(int)tk);
        exit(1);
    }
    if(n->op==H_BIN||n->op==H_ICMP){
        int d0=CG.TDN;
        if(n->op==H_BIN&&hr_is_compound_sub(n->sub)){
            /* test66 小批：值位置复合赋值——value 纪律（raw + dstof）；W2.2-S9 扩到其余运算符 */
            return hr_emit_compound_val(n);
        }
        if(n->op==H_BIN&&n->sub==-7){
            /* W2.2-S9：值位置普通赋值（H_BIN sub=-7） */
            return hr_emit_assign_val(n);
        }
        if(n->op==H_BIN&&n->sub==-2){
            /* F3-a-31 ADDR-DEREF：镜像旧 addr_of N_DEREF 的 rwcopy(eval(e))——常驻寄存器要拷进
             * 临时；tpool 结果原样返回。 */
            return rwcopy(hr_emit_expr(n->a));
        }
        if(n->op==H_BIN&&n->sub==-1){
            /* F3-a-21 TERNARY：镜像 eval_r 的 N_IF 发射（整数/指针、非位精度两臂）——
             * 条件假走 els；结果统一落 TPOOL[d0]（常驻寄存器返回值先显式搬运）；
             * 当臂求值后水位不回退（与旧路径逐条同序），到末尾才收口到 d0+1。 */
            char *els=newlbl("tern_els"), *end=newlbl("tern_end");
            hr_brfalse(n->a, els);
            int d=CG.TPOOL[d0];
            CG.TDN=d0+1;
            int a=hr_emit_expr(n->b);
            if(a!=d) emit_ri("ADDI", d, a, 0);
            emit_jal(ZERO, end);
            lbl(els);
            int b=hr_emit_expr(n->c);
            if(b!=d) emit_ri("ADDI", d, b, 0);
            lbl(end);
            CG.TDN=d0+1;
            return d;
        }
        if(n->op==H_BIN&&n->sub==H_OP_MUL
           &&(n->a->op==H_CONST||n->b->op==H_CONST)){
            /* F3-a 第九片：镜像 eval_bin 的乘法强度削减（mul_chain_cost<=12）。
             * 谓词只放行削减成立的一侧字面量形态，这里按旧路径逐条发：
             * 求值另一侧 → tacq 新寄存器 → mul_const_into 加法链 → 负则取负 →
             * 结果落 TPOOL[d0]。 */
            HirNode *nm = n->b->op==H_CONST? n->b : n->a;
            HirNode *vr = n->b->op==H_CONST? n->a : n->b;
            long long c=(long long)hr_wide_of(nm->u.w);
            if((vr->op!=H_CONST||vr->sub==-1)&&nm->sub!=-1&&c!=0&&c!=1&&c!=-1&&mul_chain_cost(c)<=12){
                int a=hr_emit_expr(vr);
                int d=tacq();
                mul_const_into(d,a,c<0?-c:c);
                if(c<0) emit_rr("SUB",d,ZERO,d);
                if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
                CG.TDN=d0+1;
                return d;
            }
        }
        if(n->op==H_BIN&&(n->sub==H_OP_AND||n->sub==H_OP_OR)){
            /* F3-a 第十六片 SMALL-1：镜像 eval_bin 的 && / || 短路发射（整数真值侧）。
             * 谓词把浮点真值/复数排除在外；标签创建序（short→logic）与旧路径一致。 */
            int a=hr_emit_expr(n->a);
            int d=dstof(a);
            emit_rr("SLTU", d, ZERO, a);
            char *shortl=newlbl("short"), *endl=newlbl("logic");
            emit_branch(n->sub==H_OP_AND?"BEQ":"BNE", d, ZERO, shortl);
            int b=hr_emit_expr(n->b);
            int bd=dstof(b);
            emit_rr("SLTU", bd, ZERO, b);
            if(bd!=d) emit_ri("ADDI", d, bd, 0);
            emit_jal(ZERO, endl);
            lbl(shortl);
            emit_ri("ADDI", d, ZERO, n->sub==H_OP_AND?0:1);
            lbl(endl);
            CG.TDN=d0+1;
            return d;
        }
        /* test66 小批：复合节点作 BIN 操作数 = raw 纪律（legacy eval 通道，cv2 实证） */
        int a=(n->a->op==H_BIN&&hr_is_compound_sub(n->a->sub))?hr_emit_compound_raw(n->a):hr_emit_expr(n->a);
        int b=(n->b->op==H_BIN&&hr_is_compound_sub(n->b->sub))?hr_emit_compound_raw(n->b):hr_emit_expr(n->b);
        { int pr=hr_emit_ptrarith(n,a,b,d0); if(pr>=0) return pr; }
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
        if(n->op==H_BIN&&(n->sub==H_OP_SHL||n->sub==H_OP_SHR)){
            /* W2.2-S9（S7）：三值本征移位——镜像 eval_bin：常量走 emit_shl_k / emit_shr_k，变量走
             * SLL / SRA（无符号 SRL）；有符号性只看左操作数（type_is_uint_t(lt)）。 */
            int uns=type_is_uint_t(n->a?n->a->ty:NULL);
            int isl=(n->sub==H_OP_SHL);
            long long k;
            if(hr_const_int_node(n->b,&k)){
                if(k<0){ fprintf(stderr,"UNSUPPORTED: 移位量为负 %lld（C 语义未定义）\n",k); exit(2); }
                if(k>4096){ fprintf(stderr,"UNSUPPORTED: 移位量 %lld 过大\n",k); exit(2); }
                if(isl) emit_shl_k(d,a,k); else emit_shr_k(d,a,k,uns);
            } else {
                if(isl) emit_rr("SLL",d,a,b);
                else emit_rr(uns?"SRL":"SRA",d,a,b);
            }
            bitint_canon_t(n->a?n->a->ty:NULL,d);
            CG.TDN=d0+1;
            return d;
        }
        if(n->op==H_BIN&&(n->sub==-5||n->sub==-6||n->sub==H_OP_XOR)){
            /* W2.2-S9（S7）：三值本征位运算 TAND(min)/TOR(max)/XOR(mod-3 加)，单条直发 */
            emit_rr(n->sub==-5?"TAND":n->sub==-6?"TOR":"XOR",d,a,b);
            { Type *brt=bitint_result_t(n->a?n->a->ty:NULL,n->b?n->b->ty:NULL);
              if(brt) bitint_canon_t(brt,d); }
            CG.TDN=d0+1;
            return d;
        }
        {   /* 符号性按两操作数类型（镜像 eval_bin 的 uns = type_is_uint_t(lt)||type_is_uint_t(rt)）：
             * 无符号除法/取模用 DIVU/REMU，比较用 SLTU。 */
            int uns=type_is_uint_t(n->a?n->a->ty:NULL)||type_is_uint_t(n->b?n->b->ty:NULL);
            if(n->op==H_ICMP) emit_rel_u(hr_cmp_insn(n->sub),d,a,b,uns);
            else {
                const char *ins=hr_bin_insn(n->sub);
                if(uns&&!strcmp(ins,"DIV")) ins="DIVU";
                else if(uns&&!strcmp(ins,"REM")) ins="REMU";
                emit_rr(ins,d,a,b);
            }
        }
        CG.TDN=d0+1;
        return d;
    }
    fprintf(stderr,"trirv_cc: internal: HIR 双轨遇到未接节点 op=%d\n",n->op);
    exit(1);
}

/* switch 段链分相遍历：phase 0=计数（*hasdef 记默认）、1=贴标签、2=分发、3=体。 */
static int hr_sw_walk(HirNode *s, int phase, int cv, char **cl, int k, int cbase,
                      const char *deflbl, int *hasdef){
    if(!s) return k;
    if(s->op==H_S_SEQ){
        k=hr_sw_walk(s->a,phase,cv,cl,k,cbase,deflbl,hasdef);
        return hr_sw_walk(s->b,phase,cv,cl,k,cbase,deflbl,hasdef);
    }
    if(s->op==H_S_CASE){
        if(phase==0) return k+1;
        if(phase==1){ cl[k]=newlbl("case"); return k+1; }
        if(phase==2){
            int t2=tacq();
            load_imm128(t2,hr_wide_of(s->a->u.w));
            emit_rr("SUB",t2,cv,t2);
            emit_branch("BEQ",t2,ZERO,cl[k]);
            CG.TDN=cbase;
            return k+1;
        }
        lbl(cl[k]);
        if(s->b){ CG.TDN=0; hr_emit_expr(s->b); CG.TDN=0; }
        return k+1;
    }
    if(s->op==H_S_DEFAULT){
        if(phase==0){ if(hasdef) *hasdef=1; return k; }
        if(phase<3) return k;
        lbl(deflbl);
        if(s->b){ CG.TDN=0; hr_emit_expr(s->b); CG.TDN=0; }
    }
    return k;
}

/* 条件为假跳 lbl：镜像 gen_brfalse 的比较快路径（SLT/SUB + 直接条件分支）。 */
static void hr_brfalse(HirNode *c, const char *lbl){
    int base=CG.TDN;
    CG.TDN=base;
    if(c&&c->op==H_ICMP){
        int a=hr_emit_expr(c->a);
        int b=hr_emit_expr(c->b);
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        const char *sl=(type_is_uint_t(c->a?c->a->ty:NULL)||type_is_uint_t(c->b?c->b->ty:NULL))?"SLTU":"SLT";
        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }
        switch(c->sub){
        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_GE: emit_rr(sl,d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_GT: emit_rr(sl,d,b,a); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_LE: emit_rr(sl,d,b,a); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_EQ: emit_rr("SUB",d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        default:       emit_rr("SUB",d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        }
        CG.TDN=base;
        return;
    }
    { int v=hr_emit_expr(c); emit_branch("BEQ",v,ZERO,lbl); }
    CG.TDN=base;
}

/* 条件为真跳 lbl：镜像 gen_brtrue 的比较快路径。 */
static void hr_brtrue(HirNode *c, const char *lbl){
    int base=CG.TDN;
    CG.TDN=base;
    if(c&&c->op==H_ICMP){
        int a=hr_emit_expr(c->a);
        int b=hr_emit_expr(c->b);
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        const char *sl=(type_is_uint_t(c->a?c->a->ty:NULL)||type_is_uint_t(c->b?c->b->ty:NULL))?"SLTU":"SLT";
        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }
        switch(c->sub){
        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_GE: emit_rr(sl,d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_GT: emit_rr(sl,d,b,a); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_LE: emit_rr(sl,d,b,a); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_EQ: emit_rr("SUB",d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        default:       emit_rr("SUB",d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        }
        CG.TDN=base;
        return;
    }
    { int v=hr_emit_expr(c); emit_branch("BNE",v,ZERO,lbl); }
    CG.TDN=base;
}

/* 操作数对齐（typed-hir.md R5；未决 1 已定「转换一律落显式节点」）：BIN/ICMP 两操作数里 char 系与
 * _Bool 的整数提升。公共类型 = 两操作数各按 cond_arm_type 提升后的常用算术转换，且须是字宽整数。
 * 只收恒落栈的窄类型，产物字节不变：它们进不了发射器的快捷形态（x=x±c 捷径要求局部常驻、乘法
 * 强度削减只认常量操作数），发射器对 CONV 的 NONE/EXT 是直通，type_is_uint_t 对它们恒假。
 * 常量操作数不动。short/enum 可常驻、ushort 按无符号参与符号性判定、同表示的 int/unsigned/long
 * 互转还没有节点：这些归 M3-10 F4，这里不碰。 */
static HirNode *hr_promote_op(HirCtx *hc, HirNode *x, Type *ct){
    int kind;
    if(!x || !x->ty || !ct || x->op == H_CONST) return x;
    if(!(is_char_t(x->ty) || type_kind(x->ty) == TY_BOOL)) return x;
    if(type_kind(x->ty) == type_kind(ct)) return x;
    kind = hir_conv_classify(x->ty, ct, H_CTX_CAST);
    if(kind != H_CONV_NONE && kind != H_CONV_EXT) return x;
    return hir_conv(hc, kind, ct, x);
}

static void hr_align_operands(HirCtx *hc, HirNode **pa, HirNode **pb){
    HirNode *a = *pa, *b = *pb;
    Type *ct;
    TypeKind ck;
    int na, nb;
    if(!a || !b || !a->ty || !b->ty) return;
    na = is_char_t(a->ty) || type_kind(a->ty) == TY_BOOL;
    nb = is_char_t(b->ty) || type_kind(b->ty) == TY_BOOL;
    if(!na && !nb) return;
    ct = type_usual_arith(CX.types, cond_arm_type(a->ty), cond_arm_type(b->ty));
    if(!ct || type_is_error(ct)) return;
    ck = type_kind(ct);
    if(ck != TY_INT && ck != TY_UINT && ck != TY_LONG && ck != TY_ULONG
       && ck != TY_LLONG && ck != TY_ULLONG) return;
    *pa = hr_promote_op(hc, a, ct);
    *pb = hr_promote_op(hc, b, ct);
}

/* RFC-M4-04 boundary: C AST→HirNode 降低主入口：表达式递归转 HIR；AST→HIR 边界核心，保留 Node*。 */
static HirNode *hr_lower(Node *n, HirCtx *hc){
    /* DEF-HIR-ADMIT-EARLYRET-01（2026-12-20）：入口判空——未支持的节点种类不得落进
     * 末尾的二元分支去对空子节点递归（此前字符串字面量就这样崩）。 */
    if(!n) return NULL;
    if(n->k==N_STR){
        /* W2.2-S3：字符串字面量 → H_SYM。符号名与旧路径叶子同形（__strocc_<o>，o = 解析期
         * strings_collect 登记的 occurrence 下标，最终布局时同样改名映射）；ty = char *。
         * 名字复制进 HIR 池（hir_sym 只存指针；不用 strdup——自举子集的在册例外只减不增）。
         * 红锁 tests/hir_str_literal.py（22 种出现位置，宿主 / 模式 0 / IR 三列）。 */
        char sb[64]; HirWord w; HirNode *sym;
        memset(&w,0,sizeof w);
        snprintf(sb,sizeof(sb),"__strocc_%d",n->strsym);
        sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w);
        if(!sym||!sym->u.symref||!sym->u.symref->name) return NULL;
        sym->ty=ast_node_ty(n);
        return sym;
    }
    if(n->k==N_NUM){
        HirWord w=hr_word_of(n->numw);
        return hir_const(hc,ast_node_ty(n),w);
    }
    if(n->k==N_PREINC||n->k==N_POSTINC){
        /* RFC-M4-03：值位置 ++/-- → H_INCDEC（a=左值地址、sub=1 前置/2 后置、
         * u.slot=±1 步长、ty=左值对象类型；与 H_S_EVAL 的左值取址同一函数）。 */
        HirNode *lv=hir_lvalue_addr(n->e,hc), *nd;
        if(!lv) return NULL;
        if(n->e->k==N_DEREF){
            HirNode *w=hir_new(hc,H_BIN);
            if(!w) return NULL;
            w->sub=-2; w->a=lv; w->ty=type_ptr(CX.types,ast_node_ty(n->e),0);
            lv=w;
        }
        nd=hir_new(hc,H_INCDEC);
        if(!nd) return NULL;
        nd->a=lv; nd->ty=ast_node_ty(n->e);
        nd->sub=(n->k==N_POSTINC)?2:1;
        nd->u.slot=(int)n->numw;
        return nd;
    }
    if(n->k==N_ASSIGN&&n->r&&n->r->k==N_BIN&&n->r->l==n->l){
        /* W2.2-S9：值位置复合赋值（自引用解糖形态）→ H_BIN 复合节点（运算符私有码见 hr_compound_sub）。 */
        return hr_compound_node(n,hc);
    }
    if(n->k==N_ASSIGN){
        /* W2.2-S9：值位置普通赋值（`(d[i] = s[i])`、链式 `a = b = 0`）→ H_BIN sub=-7：
         * a=左值地址节点（H_LOCAL/H_SYM/H_MEMBER/H_INDEX/指针值），b=右值；ty=左值类型。 */
        Type *lvty=ast_node_ty(n->l);
        HirNode *lv, *rhs, *nd;
        if(!lvty||type_is_rec_t(lvty)||!n->r) return NULL;
        lv=hir_lvalue_addr(n->l,hc);
        if(!lv) return NULL;
        rhs=hr_lower(n->r,hc);
        if(!rhs) return NULL;
        nd=hir_new(hc,H_BIN);
        if(!nd) return NULL;
        nd->sub=-7; nd->a=lv; nd->b=rhs; nd->ty=lvty; nd->u.slot=0;
        return nd;
    }
    if(n->k==N_UN){
        HirNode *a=hr_lower(n->e,hc);
        int op = !strcmp(n->s,"-")?H_OP_NEG:!strcmp(n->s,"!")?H_OP_LNOT:H_OP_NOT;
        if(!a) return NULL;
        if(strcmp(n->s,"-")==0 && ast_node_ty(n->e) && type_is_float_t(ast_node_ty(n->e))
           && !expr_has_cx_part(n->e)){
            HirNode *m=hir_new(hc,H_FUN);
            if(!m) return NULL;
            m->sub=H_OP_NEG; m->a=a; m->ty=ast_node_ty(n);
            return m;
        }
        return hir_un(hc,op,a);
    }
    if(n->k==N_CAST){
        HirNode *a=hr_lower(n->e,hc);
        Type *nt=ast_node_ty(n);
        int kind=hir_conv_classify(ast_node_ty(n->e),nt,H_CTX_CAST);
        if(!a) return NULL;
        /* F3-a-29 ARRAY-DECAY：数组源强转按同宽搬运（H_CONV_NONE；数组已降为地址）。 */
        if(kind==H_CONV_ILLEGAL&&n->e&&ast_node_ty(n->e)
           &&type_kind(ast_node_ty(n->e))==TY_ARRAY)
            kind=H_CONV_NONE;
        /* W2.2-S10.5：legacy eval_cast 对目标 TY_CHAR 无条件 mod 243（包括 char 系等宽源与指针源）；
         * 分类器按表示宽只给 NONE/PTRINT，这里改落 H_CONV_TRUNC（发射器已有 mod 分支）。 */
        if(nt&&type_kind(nt)==TY_CHAR&&(kind==H_CONV_NONE||kind==H_CONV_PTRINT)) kind=H_CONV_TRUNC;
        return (nt&&type_kind(nt)==TY_VOID)?a:hir_conv(hc,kind,nt,a);
    }
    if(n->k==N_SIZEOF){
        /* F3-a-25 SIZEOF：镜像 eval_leaf 的 N_SIZEOF 折叠（tacq + load_imm，不走常量池缓存）。
         * H_CONST 置 sub=-1 标记：发射器所有按字面量 H_CONST 走的快路径据此让路。 */
        Type *sof=n->cx?n->cx->fty:NULL;
        int sz = sof ? (int)type_size(sof)
             : (n->e&&n->e->k==N_STR) ? n->e->slen
             : (n->e ? (int)type_size(ast_node_ty(n->e)) : 9);
        HirWord w=hr_word_of(sz); HirNode *m;
        m=hir_const(hc,ast_node_ty(n),w);
        if(m) m->sub=-1;
        return m;
    }
    if(n->k==N_IF){
        /* F3-a-21 TERNARY：值语境三目 → H_BIN 三目形态（sub=-1，a=cond、b=then、c=els）。
         * 不新增 hir.h 枚举；发射器在 H_BIN 入口优先认 sub=-1。 */
        HirNode *c=hr_lower(n->cond,hc), *t=hr_lower(n->then,hc), *e=hr_lower(n->els,hc);
        HirNode *m;
        if(!c||!t||!e) return NULL;
        m=hir_new(hc,H_BIN);
        if(!m) return NULL;
        m->sub=-1; m->a=c; m->b=t; m->c=e; m->ty=ast_node_ty(n);
        return m;
    }
    if(n->k==N_CALL){
        HirNode *argbuf[8], **args=argbuf, *callee, *cn;
        HirWord w;
        int i, indirect, via_var=0;
        if(!hir_call_fast_ok(n)) return NULL;
        indirect = (n->s[0]=='(');
        if(!indirect&&!hir_fn_defined(n->s)&&(findloc(n->s)||global_find(n->s))) via_var=1;
        if(n->cx->nargs>8){
            args=arena_alloc_zero(&hc->pool,(size_t)n->cx->nargs*sizeof(HirNode*));
            if(!args) return NULL;
        }
        for(i=0;i<n->cx->nargs;i++){
            Node *a=n->cx->args[i];
            if(a->k==N_NUM){
                w=hr_word_of(a->numw);
                args[i]=hir_const(hc,ast_node_ty(a),w);
            } else if(a->k==N_VAR){
                args[i]=hr_lower(a,hc);          /* F3-a-29 ARRAY-DECAY：局部数组实参经 H_FRAME 首地址 */
            } else {
                /* 一般实参表达式：直接降到值树（hr_lower） */
                args[i]=hr_lower(a,hc);
            }
            if(!args[i]) return NULL;
            /* S18：实参整浮转换显式化（H_CONV；u.slot=1 记号 = 求值后按当前 TDN 转换，
             * 镜像 eval_call 慢路径在 eval(arg) 之后调 emit_ftruth/emit_fcvt_raw 的次序）。 */
            { Type *at=ast_node_ty(a), *pa=hir_call_arg_adt(n,i);
              if(pa&&at&&!expr_has_cx_part(a)&&!type_is_complex_t(at)&&!type_is_complex_t(pa)){
                  int ck=hir_conv_classify(at,pa,H_CTX_ARG);
                  if((ck==H_CONV_TRUTH&&type_is_float_t(at))||ck==H_CONV_I2F||ck==H_CONV_F2I){
                      HirNode *cv=hir_conv(hc,ck,pa,args[i]);
                      if(!cv) return NULL;
                      cv->u.slot=1;
                      args[i]=cv;
                  }
              } }
        }
        if(via_var){
            /* W2.2-S10：函数指针变量裸名调用——被调对象值节点（局部=H_LOCAL / 全局=LOAD(SYM)），
             * 走间接通道（sub=1：慢路径 + 参数块 t6 + 实参装载后 JALR）。 */
            LocVar *v=findloc(n->s);
            if(v){
                if(v->is_static){
                    Global *g=v->g;
                    memset(&w,0,sizeof w);
                    callee=hir_sym(hc,g->name,w);
                    if(callee){ callee->ty=type_ptr(CX.types,g->adt,0); callee=hir_load(hc,g->adt,0,callee); }
                } else {
                    callee=hir_new(hc,H_LOCAL);
                    if(callee){ callee->u.slot=(int)(v-CG.LOC); callee->ty=v->adt; }
                }
            } else {
                Global *g=global_find(n->s);
                memset(&w,0,sizeof w);
                callee=hir_sym(hc,n->s,w);
                if(callee){ callee->ty=type_ptr(CX.types,g->adt,0); callee=hir_load(hc,g->adt,0,callee); }
            }
            if(!callee) return NULL;
            indirect=1;
        } else if(indirect){
            /* F3-a-19 SMALL-4：目标表达式（镜像 call_target_reg 的解引用跳过规则） */
            Node *t=n->e;
            Type *tt=ast_node_ty(t);
            if(t->k==N_DEREF&&!(tt&&type_kind(tt)==TY_PTR)) callee=hr_lower(t->e,hc);
            else callee=hr_lower(t,hc);
        } else {
            memset(&w,0,sizeof w);
            callee=hir_sym(hc,n->s,w);
        }
        if(!callee) return NULL;
        { Type *ptbuf[8], **pt=ptbuf, *rt=call_ret_adt(n), *ft;
          if(!rt) rt=type_basic(CX.types,TY_INT);   /* W2.2-S14：无原型/隐式声明调用缺省 int */
          /* W2.2-S4：变参被调方的函数类型只带定参、带上变参标志；各实参的落位类型与准入同口径。 */
          if(n->cx->nargs>8){
              pt=arena_alloc_zero(&hc->pool,(size_t)n->cx->nargs*sizeof(Type*));
              if(!pt) return NULL;
          }
          { int nfx=fn_fixed_nparams(n->s), nv=!indirect&&fn_is_variadic(n->s); if(nfx<0||nfx>n->cx->nargs) nfx=n->cx->nargs;
            for(i=0;i<n->cx->nargs;i++) pt[i]=hir_call_arg_adt(n,i);
            ft=type_func(CX.types,rt,pt,nv?nfx:n->cx->nargs,nv); }
          cn=hir_call(hc,ft,callee,NULL,args,n->cx->nargs);
          if(cn&&indirect) cn->sub=1;                  /* sub=1：间接调用标记 */
          return cn; }
    }
    if(n->k==N_VAR){
        LocVar *lv=findloc(n->s);
        if(lv){
            HirNode *loc;
            if(lv->is_static){
                Global *g=lv->g;
                HirWord w;
                if(!g) return NULL;
                memset(&w,0,sizeof w);
                loc=hir_sym(hc,g->name,w);
                if(!loc) return NULL;
                loc->ty=type_ptr(CX.types,lv->adt,0);
                if(lv->adt&&type_kind(lv->adt)==TY_ARRAY){
                    loc->ty=type_ptr(CX.types,type_base(lv->adt),0);
                    return loc;
                }
                return hir_load(hc,lv->adt,0,loc);
            }
            /* F3-a-29 ARRAY-DECAY：局部数组名退化为首元素地址（H_FRAME）。ty = ptr(元素)——数组名作值表达式的
             * C 类型，与全局数组名分支（F3-a-14）同形。
             * DEF-HIR-ARRDECAY-SCALE-01（2026-12-21，矩阵 #109）：此前写 ptr(数组)（只为过 T11 槽校验），而发射器
             * 按 ty 的被指向类型取缩放与存储宽度——`arr + i` 按整个数组缩放、`a - p` 除以整个数组的大小、`*arr = v`
             * 发成宽存。T11 相应增补「数组槽 + 被指向类型 = 元素类型」放行（hr_slot_check_walk）。
             * 红锁 tests/hir_arrdecay_arith.py（11 种元素类型 × 15 形态 + 7 对照，宿主 / 模式 0 / IR 三列）。 */
            if(lv->adt&&type_kind(lv->adt)==TY_ARRAY){
                loc=hir_new(hc,H_FRAME);
                if(!loc) return NULL;
                loc->u.slot=(int)(lv-CG.LOC);
                loc->ty=type_ptr(CX.types,type_base(lv->adt),0);
                return loc;
            }
            loc=hir_new(hc,H_LOCAL);
            if(!loc) return NULL;
            loc->u.slot=(int)(lv-CG.LOC);
            loc->ty=lv->adt;
            return loc;
        }
    }
    if(n->k==N_ADDR&&n->e){
        if(n->e->k==N_DEREF){
            /* F3-a-31 ADDR-DEREF：&*p 的地址 = p 的值（旧 addr_of：rwcopy(eval(e))）。
             * H_BIN 节点 sub=-2 标记 rwcopy 包装：发射器入口按 sub==-2 产 rwcopy(子值)。 */
            HirNode *a;
            if(!n->e->e||!hir_expr_tree(n->e->e)) return NULL;
            a=hr_lower(n->e->e,hc);
            if(!a) return NULL;
            { HirNode *m=hir_new(hc,H_BIN);
              if(!m) return NULL;
              m->sub=-2; m->a=a; m->ty=ast_node_ty(n);
              return m; }
        }
        if(n->e->k==N_INDEX){                              /* W2.2-S5：&arr[i] = 下标元素地址 */
            return hr_index_addr(n->e,hc);
        }
        if(n->e->k==N_VAR){
            LocVar *lv=findloc(n->e->s);
            if(lv){
                HirNode *f;
                if(lv->is_static){
                    HirWord w;
                    if(!lv->g||!lv->adt) return NULL;
                    memset(&w,0,sizeof w);
                    f=hir_sym(hc,lv->g->name,w);
                    if(!f) return NULL;
                    f->ty=type_ptr(CX.types,lv->adt,0);
                    return f;
                }
                if(!lv->spilled||lv->is_vla||!lv->adt) return NULL;
                f=hir_new(hc,H_FRAME);
                if(!f) return NULL;
                f->u.slot=(int)(lv-CG.LOC); f->ty=type_ptr(CX.types,lv->adt,0);
                return f;
            }
            /* 全局对象：落到下方 H_SYM 分支 */
        } else if(n->e->k==N_MEMBER){
            HirNode *m=hir_lvalue_addr(n->e,hc);
            if(!m) return NULL;
            return m;
        } else return NULL;
    }
    if(n->k==N_VAR||n->k==N_ADDR){
        Node *v = (n->k==N_ADDR)? n->e : n;
        Global *g=global_find(v->s);
        HirWord w;
        HirNode *sym;
        if(!g){
            if(n->k!=N_VAR||!is_known_fn(v->s)) return NULL;   /* F3-a-15 GLOBAL-UNKNOWN：函数名作值 */
            memset(&w,0,sizeof w);
            sym=hir_sym(hc,v->s,w);
            if(!sym) return NULL;
            sym->ty=ast_node_ty(n);
            return sym;
        }
        memset(&w,0,sizeof w);
        sym=hir_sym(hc,v->s,w);
        sym->ty=type_ptr(CX.types,g->adt,0);
        if(n->k==N_ADDR) return sym;
        if(g->adt&&type_kind(g->adt)==TY_ARRAY){          /* F3-a-14 GLOBAL-ARRAY：数组名退化为首地址（镜像 addr_of 的 H_SYM） */
            sym->ty=type_ptr(CX.types,type_base(g->adt),0);
            return sym;
        }
        return hir_load(hc,g->adt,0,sym);                 /* 标量/指针全局：按值取 */
    }
    if(n->k==N_DEREF){
        Type *bt=ast_node_ty(n->e);
        Type *ty=bt?type_base(bt):NULL;
        HirNode *a=hr_lower(n->e,hc);
        if(!a||!ty) return NULL;
        if(type_kind(ty)==TY_ARRAY){
            /* W2.2-S8：指向数组的指针解引用 = 数组首地址（旧 eval_r 的 addr_of(n)=rwcopy） */
            HirNode *m=hir_new(hc,H_BIN);
            if(!m) return NULL;
            m->sub=-2; m->a=a; m->ty=type_ptr(CX.types,type_base(ty),0);
            return m;
        }
        return hir_load(hc,ty,0,a);
    }
    if(n->k==N_INDEX){
        /* F3-a-27 INDEX：下标值 = hir_load(et, H_INDEX 地址)；地址构造见 hr_index_addr。 */
        Type *bt=ast_node_ty(n->l);
        Type *et=bt?type_base(bt):NULL;
        HirNode *ix=hr_index_addr(n,hc);
        if(!ix||!et) return NULL;
        if(type_kind(et)==TY_ARRAY){
            /* W2.2-S8：元素是数组 → 值 = 行首地址（旧 eval_r 的 pa）；类型退化为 ptr(元素) */
            HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,type_base(et),0),ix);
            return c?c:ix;
        }
        return hir_load(hc,et,0,ix);
    }
    if(n->k==N_MEMBER){
        Type *bt=ast_node_ty(n->l);
        Type *mt=ast_node_ty(n);
        HirNode *base;
        TypeStruct *sd;
        int off=-1,i;
        if(!n->arrow&&n->l->k==N_MEMBER){
            /* T0c-2 片 3：链的中间基址取**地址**（hir_lvalue_addr 不带 load；
             * 值装载只发生在最外层的 hir_load）。 */
            base=hir_lvalue_addr(n->l,hc);
        } else if(!n->arrow&&n->l->k==N_CALL){
            base=hr_lower(n->l,hc);
        } else if(!n->arrow&&n->l->k==N_INDEX){
            /* W2.2-S6：arr[i].f 的基址 = 下标元素地址（H_INDEX），H_MEMBER 取偏移后装载。 */
            base=hr_index_addr(n->l,hc);
        } else if(!n->arrow){
            /* F3-a-32 MEMBER-DOT-LOCAL：点号基址=局部/形参结构体（H_FRAME）或全局结构体（H_SYM）。 */
            LocVar *lvv=findloc(n->l->s);
            Global *g=NULL;
            HirWord w;
            if(n->l->k!=N_VAR) return NULL;
            if(lvv){
                if(!lvv->adt||(type_kind(lvv->adt)!=TY_STRUCT&&type_kind(lvv->adt)!=TY_UNION)||!lvv->spilled) return NULL;
                base=hir_new(hc,H_FRAME);
                if(!base) return NULL;
                base->u.slot=(int)(lvv-CG.LOC); base->ty=type_ptr(CX.types,lvv->adt,0);
            } else {
                g=global_find(n->l->s);
                if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return NULL;
                memset(&w,0,sizeof w);
                base=hir_sym(hc,n->l->s,w);
                if(!base) return NULL;
                base->ty=type_ptr(CX.types,g->adt,0);
            }
        } else base=hr_lower(n->l,hc);
        if(n->arrow&&bt) bt=type_base(bt);     /* 同谓词 */
        sd=bt?type_struct_info(bt):NULL;
        if(!base||!sd||!mt) return NULL;
        for(i=0;i<sd->nfields;i++)
            if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s)){ off=(int)sd->fields[i].offset; break; }
        if(off<0) return NULL;
        {
            HirNode *m=hir_new(hc,H_MEMBER);
            if(!m) return NULL;
            m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;
            if(type_kind(mt)==TY_ARRAY){
                /* W2.2-S8：数组成员的值 = 首地址（旧 eval_r 的 pa）；类型退化为 ptr(元素) */
                HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,type_base(mt),0),m);
                return c?c:m;
            }
            if(hirl_is_rec(mt)){ m->ty=mt; return m; }   /* 聚合体成员值 = 地址（旧 eval_r 的 pa） */
            return hir_load(hc,mt,0,m);
        }
    }
    /* DEF-HIR-ADMIT-EARLYRET-01：只有二元表达式走这一支，其余未支持的种类显式返回空。 */
    if(n->k!=N_BIN||!n->s) return NULL;
    {
        int cmp=hir_cmp_op(n->s);
        HirNode *a=hr_lower(n->l,hc), *b=hr_lower(n->r,hc);
        Type *lt=ast_node_ty(n->l), *rt=ast_node_ty(n->r);
        int lf=lt&&type_is_float_t(lt), rf=rt&&type_is_float_t(rt);
        if(!a||!b) return NULL;
        hr_align_operands(hc,&a,&b);      /* R5：char 系/_Bool 操作数的整数提升落显式 CONV */
        if(lf||rf){
            /* S18：浮点二元接既有 H_FCMP / H_FBIN。混合一侧的隐式整数提升落 H_CONV
             * （u.slot=2 记号 = 由 H_FCMP/H_FBIN 发射器按 legacy eval_bin 次序、在两操作数
             * 求值之后统一用 d0+2 转换；显式 cast 的 marker=0 不受此记号影响）。 */
            Type *ft=ast_node_ty(n);
            HirNode *res;
            if(!ft||!type_is_float_t(ft)) ft=lf?lt:rt;
            if(cmp>=0){
                if(!lf){
                    int k=hir_conv_classify(a->ty,ft,H_CTX_CAST);
                    if(k!=H_CONV_I2F) return NULL;
                    a=hir_conv(hc,k,ft,a);
                    if(!a) return NULL;
                    a->u.slot=2;
                }
                if(!rf){
                    int k=hir_conv_classify(b->ty,ft,H_CTX_CAST);
                    if(k!=H_CONV_I2F) return NULL;
                    b=hir_conv(hc,k,ft,b);
                    if(!b) return NULL;
                    b->u.slot=2;
                }
                res=hir_cmp(hc,1,cmp,a,b);
                if(res) res->ty=type_basic(CX.types,TY_INT);
                return res;
            }
            if(strcmp(n->s,"+")&&strcmp(n->s,"-")&&strcmp(n->s,"*")&&strcmp(n->s,"/"))
                return NULL;
            if(!lf){
                int k=hir_conv_classify(a->ty,ft,H_CTX_CAST);
                if(k!=H_CONV_I2F) return NULL;
                a=hir_conv(hc,k,ft,a);
                if(!a) return NULL;
                a->u.slot=2;
            }
            if(!rf){
                int k=hir_conv_classify(b->ty,ft,H_CTX_CAST);
                if(k!=H_CONV_I2F) return NULL;
                b=hir_conv(hc,k,ft,b);
                if(!b) return NULL;
                b->u.slot=2;
            }
            res=hir_fbin(hc,hr_bin_sub(n->s),a,b);
            if(res) res->ty=ft;
            return res;
        }
        if(cmp>=0){
            HirNode *cnode=hir_cmp(hc,0,cmp,a,b);
            if(cnode) cnode->ty=type_basic(CX.types,TY_INT);   /* 比较结果恒为 int（DEF-FCMP-TYPE-01） */
            return cnode;
        }
        {
            int sub=hr_bin_sub(n->s);
            HirNode *bnode=hir_bin(hc,sub,a,b);
            if(bnode) bnode->ty=ast_node_ty(n);   /* 结果类型按常用算术转换（hir_bin 只填 a->ty，混符号时会错） */
            return bnode;
        }
    }
}

/* F3-b 第二片（T11）：从 HIR 树收集「帧槽使用」并做范围与类型自检——校验器吃 IR 的第一步。
 * 现阶段 H_LOCAL / H_FRAME 的 u.slot 就是 CG.LOC 下标（帧槽表本体是下一片的 HirSlot 重构）。
 * 判据（与 typed-hir.md T11 一致）：
 *   - 槽号在 [0, CG.NLOC) 内（越界即报错）；
 *   - H_LOCAL：槽对象是标量（非聚合体），且 ty 与对象语义类型同型（指针相等或 kind 相同）；
 *   - H_FRAME：是取地址，槽对象类型与 ty 的被指向类型一致，且对象已落栈（spilled）；
 *     数组槽另认「被指向类型 = 元素类型」（数组名退化 = 首元素地址；DEF-HIR-ARRDECAY-SCALE-01）。
 * 违规一律停在编译期（内部错误，进程退出非 0），不得静默生成代码。 */
/* F3-b 第三片：带类型的帧槽表。发射前从编译器的局部表建 HirFunction.slots——
 * 每个条目一个 HirSlot（形参 H_SLOT_PARAM、其余 H_SLOT_LOCAL；ty=语义类型；align=自然对齐）。
 * 现阶段槽号与 CG.LOC 下标一一对应（H_LOCAL / H_FRAME 的 u.slot 即该下标）；帧槽与局部表
 * 分开编号是契约的最终形态，留待后续片。slots 由 hir_slot_new 分配，函数结束即 free。 */
static void hr_build_slots(HirFunction *fn){
    int i;
    memset(fn,0,sizeof *fn);
    fn->name=CG.CURFN;
    fn->fty=NULL;
    fn->is_static=0;
    for(i=0;i<CG.NLOC;i++){
        LocVar *v=&CG.LOC[i];
        int kind=(i<CG.NFIXED)?H_SLOT_PARAM:H_SLOT_LOCAL;
        int al=v->adt?(int)type_align(v->adt):0;
        if(hir_slot_new(fn,v->adt,kind,al)<0){
            fprintf(stderr,"trirv_cc: internal: 帧槽表分配失败（T11）\n"); exit(125);
        }
    }
}
/* T11 槽校验：读 HirFunction.slots（槽号在表内、槽类型存在、节点类型与槽一致）。
 * 「是否落栈」不在 HirSlot 契约里，仍由编译器局部表 CG.LOC[sl].spilled 提供。 */
static int hr_slot_check_walk(HirNode *n,const HirFunction *fn){
    int bad=0;
    if(!n) return 0;
    if(n->op==H_LOCAL||n->op==H_FRAME){
        int sl=n->u.slot;
        const HirSlot *s;
        if(!fn||sl<0||sl>=fn->nslots){ fprintf(stderr,"[hir_slot] 槽号越界：%s slot=%d nslots=%d\n",
            n->op==H_LOCAL?"H_LOCAL":"H_FRAME",sl,fn?fn->nslots:0); return 1; }
        s=&fn->slots[sl];
        if(!s->ty){ fprintf(stderr,"[hir_slot] 槽无语义类型：slot=%d\n",sl); return 1; }
        if(n->op==H_LOCAL){
            if(n->ty&&n->ty!=s->ty&&type_kind(n->ty)!=type_kind(s->ty)){
                fprintf(stderr,"[hir_slot] H_LOCAL 类型与槽不符：slot=%d n->ty=%d slot.ty=%d\n",
                    sl,(int)type_kind(n->ty),(int)type_kind(s->ty)); return 1; }
            /* 聚合体 ABI 批 A：聚合体槽的 H_LOCAL 合法（值语境=首地址，H_LOCAL 发射器
               已按 hirl_is_rec 返回 addr_add_off）；ARRAY 仍拒。 */
            if(type_kind(s->ty)==TY_ARRAY){
                fprintf(stderr,"[hir_slot] H_LOCAL 指向数组槽：slot=%d\n",sl); return 1; }
        } else {
            Type *bt=n->ty?type_base(n->ty):NULL;
            /* 聚合体 ABI 批 A：sret 合成槽（槽 ty=结构体本身，H_FRAME 取地址）按
               kind 同型放行；其余指针解引用口径不变。
               DEF-HIR-ARRDECAY-SCALE-01：数组槽上的 H_FRAME 另认「被指向类型 = 元素类型」——数组名退化
               = 首元素地址，与数组对象首址同址；只此一种（被指向类型须恰为元素类型），别的仍拒。 */
            if(!bt||!(bt==s->ty
                      ||(hirl_is_rec(s->ty)&&type_kind(bt)==type_kind(s->ty))
                      ||(type_kind(s->ty)==TY_ARRAY&&bt==type_base(s->ty)))){
                fprintf(stderr,"[hir_slot] H_FRAME 被指向类型与槽不符：slot=%d\n",sl); return 1; }
            if(sl<CG.NLOC&&!CG.LOC[sl].spilled){ fprintf(stderr,"[hir_slot] H_FRAME 槽对象未落栈：slot=%d\n",sl); return 1; }
        }
    }
    if(n->op==H_S_STORE){ if(n->a) bad+=hr_slot_check_walk(n->a,fn); if(n->b) bad+=hr_slot_check_walk(n->b,fn); return bad; }
    bad+=hr_slot_check_walk(n->a,fn); bad+=hr_slot_check_walk(n->b,fn); bad+=hr_slot_check_walk(n->c,fn);
    if(n->op==H_CALL&&n->u.call){
        HirCall *c=n->u.call; int i;
        for(i=0;i<c->nargs;i++) bad+=hr_slot_check_walk(c->args[i],fn);
    }
    /* H_SWITCH 的 case 链挂在 b，已由上面覆盖 */
    return bad;
}
/* T11 白盒自检（TRV_HIR_SLOT_SELFTEST=1）：用栈上的假 LocVar 表验证七类判定。 */
static int hr_slot_selftest(void){
    int n=0,bad=0;
    LocVar arr[3]; HirNode t; HirFunction fn;
    LocVar *old=CG.LOC; int oldn=CG.NLOC;
    int made_types=0;
    if(!CX.types){ CX.types=type_ctx_new(NULL); made_types=1; }
    memset(arr,0,sizeof arr);
    arr[0].name="s_int"; arr[0].adt=type_basic(CX.types,TY_INT); arr[0].spilled=1;
    arr[1].name="s_ptr"; arr[1].adt=type_ptr(CX.types,type_basic(CX.types,TY_INT),0); arr[1].spilled=0;
    arr[2].name="s_arr"; arr[2].adt=type_array(CX.types,type_basic(CX.types,TY_INT),3,0); arr[2].spilled=1;
    CG.LOC=arr; CG.NLOC=3; CG.NFIXED=1;
    memset(&fn,0,sizeof fn);
    { int i; for(i=0;i<3;i++) hir_slot_new(&fn,arr[i].adt,i==0?H_SLOT_PARAM:H_SLOT_LOCAL,0); }
    memset(&t,0,sizeof t);
    t.op=H_LOCAL; t.u.slot=0; t.ty=arr[0].adt;
    n++; if(hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：合法 H_LOCAL 被拒\n"); }
    t.u.slot=5;
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：槽号越界未被拒\n"); }
    t.u.slot=2; t.ty=arr[2].adt;
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：聚合体槽上的 H_LOCAL 未被拒\n"); }
    t.op=H_FRAME; t.u.slot=0; t.ty=type_ptr(CX.types,arr[0].adt,0);
    n++; if(hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：合法 H_FRAME 被拒\n"); }
    t.u.slot=1; t.ty=type_ptr(CX.types,arr[1].adt,0);   /* 槽 1 = 指针对象（未落栈），&槽 1 的类型是指向它的指针 */
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：未落栈槽上的 H_FRAME 未被拒\n"); }
    t.u.slot=2; t.ty=type_ptr(CX.types,type_base(arr[2].adt),0);   /* DEF-HIR-ARRDECAY-SCALE-01：数组名退化 = 首元素地址 */
    n++; if(hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：数组槽上退化的 H_FRAME 被拒\n"); }
    t.ty=type_ptr(CX.types,type_basic(CX.types,TY_CHAR),0);
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：数组槽上被指向类型不符的 H_FRAME 未被拒\n"); }
    free(fn.slots);
    CG.LOC=old; CG.NLOC=oldn;
    /* 临时 TypeCtx 不释放：类型对象在自举口径下是欠账（OWNERSHIP 第 8 组 debt：从未被调用），
     * 且本自检在 main 早期返回、进程即退出，不构成常驻泄漏。 */
    (void)made_types;
    fprintf(stderr,"HIR_SLOT_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}
/* 聚合体 ABI 批 A（进程内路径）：HIR 树的 sret 调用点缓冲配槽——每个「返回聚合体
 * 的 H_CALL」在 CG.LOC 追加合成槽（is_static=1：跳过寄存器分配与 spillbase 调整），
 * off = CG.SRET_BASE + cur（gen_func 的帧布局已含 sret_bytes——AST 侧 sret_slot_walk
 * 15336 先行累计），c->sret_buf 指向该槽的 H_FRAME 节点（地址语义）。 */
static int hir_sret_buf_walk(HirNode *n, HirCtx *hc, int *cur){
    int i;
    if(!n) return 0;
    if(n->op == H_CALL && n->u.call){
        HirCall *c = n->u.call;
        /* 同 hirl_sret_walk：装载路径 c->fty 为空时以节点 ty（=返回类型）为准 */
        Type *rt = c->fty ? type_ret(c->fty) : n->ty;
        if(rt && hirl_is_rec(rt)){
            /* 聚合体 ABI 批 C 改形：无条件暂存（消费端产物，生产者不再预置 sret_buf） */
            LocVar *v = loc_new();
            HirNode *b;
            if(!v) return -1;
            v->name = "__sretbuf";
            v->ty = "int*";
            v->adt = rt;
            v->spilled = 1;
            v->is_static = 1;
            v->scope = CG.CUR_SCOPE;
            v->off = CG.SRET_BASE + *cur;
            *cur += (int)type_size(rt);
            b = hir_new(hc, H_FRAME);
            if(!b) return -1;
            b->u.slot = (int)(v - CG.LOC);
            b->ty = type_ptr(CX.types, rt, 0);
            c->sret_buf = b;
        }
        for(i = 0; i < c->nargs; i++)
            if(hir_sret_buf_walk(c->args[i], hc, cur)) return -1;
    }
    if(hir_sret_buf_walk(n->a, hc, cur)) return -1;
    if(hir_sret_buf_walk(n->b, hc, cur)) return -1;
    if(hir_sret_buf_walk(n->c, hc, cur)) return -1;
    return 0;
}

/* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：发射前的结构校验——树内 lowering 手工搭的节点（hir_stmt /
 * hir_new 站点）不得带空子节点进入发射器。值节点按 cc/hir.h 的节点表核必需子节点（构造器
 * hir_bin / hir_load 一类天然满格，这里兜的是手工站点）；语句只认树内 lowering 会产出的 12 种。
 * 违规 = 内部错误（进程退出非 0、不出产物），与 T11 帧槽校验同一口径，不得静默生成代码。 */
static int hr_val_struct_bad(HirNode *n){
    int need;
    if(!n) return 1;
    if(n->op==H_CONST||n->op==H_SYM||n->op==H_FRAME||n->op==H_LOCAL) return 0;
    if(n->op==H_CALL){
        HirCall *c=n->u.call; int i;
        if(!n->a||!c||c->nargs<0) return 1;
        for(i=0;i<c->nargs;i++) if(!c->args||hr_val_struct_bad(c->args[i])) return 1;
        return 0;
    }
    if(n->op==H_BIN&&n->sub==-1)          /* 三目：a 条件、b 则、c 否 */
        return !n->a||!n->b||!n->c||hr_val_struct_bad(n->a)||hr_val_struct_bad(n->b)||hr_val_struct_bad(n->c);
    if(n->op==H_BIN&&n->sub==-2) need=1;  /* rwcopy：只有 a */
    else if(n->op==H_ADD||n->op==H_SUB||n->op==H_ICMP||n->op==H_FCMP||n->op==H_FBIN
            ||n->op==H_INDEX||n->op==H_BIN) need=2;
    else if(n->op==H_LOAD||n->op==H_MEMBER||n->op==H_CONV||n->op==H_UN||n->op==H_FUN
            ||n->op==H_VAARG||n->op==H_INCDEC) need=1;
    else return 1;                        /* H_NONE / 表外种类 */
    if(!n->a||hr_val_struct_bad(n->a)) return 1;
    return need==2&&(!n->b||hr_val_struct_bad(n->b));
}

static int hr_tree_struct_bad(HirNode *n){
    if(!n) return 1;
    if(n->op==H_S_SEQ)                    /* 空链（a、b 皆空）合法 */
        return n->a? hr_tree_struct_bad(n->a)||(n->b?hr_tree_struct_bad(n->b):0) : n->b!=NULL;
    if(n->op==H_S_IF)
        return !n->a||!n->b||hr_val_struct_bad(n->a)||hr_tree_struct_bad(n->b)||(n->c?hr_tree_struct_bad(n->c):0);
    if(n->op==H_S_LOOP)
        return !n->b||(n->a?hr_val_struct_bad(n->a):0)||hr_tree_struct_bad(n->b)||(n->c?hr_tree_struct_bad(n->c):0);
    if(n->op==H_S_SWITCH)
        return !n->a||hr_val_struct_bad(n->a)||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_CASE)
        return !n->a||hr_val_struct_bad(n->a)||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_DEFAULT)
        return n->a!=NULL||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_BREAK||n->op==H_S_CONTINUE)
        return n->a!=NULL||n->b!=NULL||n->c!=NULL;
    if(n->op==H_S_RETURN)
        return (n->a?hr_val_struct_bad(n->a):0)||n->b!=NULL||n->c!=NULL;
    if(n->op==H_S_STORE||n->op==H_S_COPY)
        return !n->a||!n->b||hr_val_struct_bad(n->a)||hr_val_struct_bad(n->b);
    if(n->op==H_S_EVAL)
        return !n->a||hr_val_struct_bad(n->a)||n->b!=NULL||n->c!=NULL;
    return 1;                             /* 树内 lowering 不产出的语句种类，或值节点站在语句位 */
}

/* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：返回 1 = 函数体已按 IR 发射；0 = lowering 失败，调用方
 * 改走旧路径（整函数回退）。此前树为空时函数体被静默发成空，调用方仍记本函数走了 IR。 */
static int gen_tree_body_via_hir(Node *body){
    HirCtx *hc=hir_ctx_new(CX.types);
    HirNode *tree;
    HirFunction fn;
    if(!hc){ fprintf(stderr,"trirv_cc: HIR ctx oom\n"); exit(125); }
    tree=hir_tree_lower(body,hc,0);
    if(!tree){ hir_ctx_free(hc); return 0; }
    if(hr_tree_struct_bad(tree)){
        fprintf(stderr,"trirv_cc: internal: HIR 树结构校验失败（发射前）\n"); exit(1);
    }
    /* 聚合体 ABI 批 A：sret 缓冲配槽（T11 校验前——合成槽也在 H_FRAME 里被校验） */
    if(tree){   /* 树里可能有对 sret 函数的调用（本函数不 sret 也一样） */
        int sc = 0;
        if(hir_sret_buf_walk(tree, hc, &sc)){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    }
    hr_build_slots(&fn);
    if(tree&&hr_slot_check_walk(tree,&fn)){
        fprintf(stderr,"trirv_cc: internal: HIR 帧槽校验失败（T11）\n"); exit(1);
    }
    CG.TDN=0;
    if(tree) hr_emit_expr(tree);
    CG.TDN=0;
    free(fn.slots);
    hir_ctx_free(hc);
    return 1;
}

static void gen_func(Node*f){
    CG.NLOC=0; CG.CMPD_USED=0; memset(CG.USEDREG,0,sizeof(CG.USEDREG)); CG.NLOOP=0; CG.CURFN=f->s; CG.NFIXED=f->fx->nparams;
    CG.HIR_CALL_DEPTH=0;
    CG.NVMTV=0;                         /* 步长表按函数登记：形参序号在每个函数里重新数，不能沿用前面函数的条目 */
    for(int i=0;i<256;i++) CG.VLA_MARK[i]=-1;
    CG.NBLK=0;
    CG.NGOTOL=CG.NGOTOG=0;                                /* C2：per-function 标签集 */
    /* 0.1.20：函数级作用域树。0=根，1=形参，2=函数体块，其后动态子节点。 */
    CG.NSCOPE=0; scope_new(-1); int pscope=scope_new(0); CG.CUR_SCOPE=pscope;

    CG.FUNC_EPILOGUE=newlbl("epi");
    int anycall=has_any_call(f->fx->fbody);
    int hascall=has_call(f->fx->fbody);
    for(int vi=0;vi<SYM.NVMT;vi++) if(SYM.VMT[vi].fn==f){
        for(int d=0;d<SYM.VMT[vi].ndims;d++)
            if(SYM.VMT[vi].stat[d]<0 && has_call(SYM.VMT[vi].dim[d])){
                anycall=1; hascall=1;
            }
    }
    /* sret：返回 struct 的函数多一个隐藏参数 a0 = 调用方给的返回缓冲地址。
     * 参数寄存器的编号整体后移一位（a1..a7），与 Python 后端一致。 */
    CG.FUNC_SRET = struct_of(f->fx->ret_adt)!=NULL;   /* C2-a；M3-3b B2：语义键 */
    CG.FUNC_RET_BYTES = CG.FUNC_SRET ? (int)type_size(f->fx->ret_adt) : 0;   /* C3 */
    CG.FUNC_RET_ADT = f->fx->ret_adt;   /* B4-e：return 整浮转换判据（fsem 侧同源） */
    CG.FUNC_RET_BITW = 0; CG.FUNC_RET_BITS = 0;
    { Type*rat=f->fx->ret_adt;   /* C2-d：本单元定义恒有语义返回类型（导入函数不进 gen_func） */
      if(rat&&type_kind(rat)==TY_BITINT){ CG.FUNC_RET_BITW=rat->bit_width; CG.FUNC_RET_BITS=rat->bit_signed; }   /* C2-f：语义版 */
      CG.FUNC_RET_BOOL = rat&&type_kind(rat)==TY_BOOL; }
    int abase = CG.FUNC_SRET?1:0;
    pp_set(!anycall&&!f->fx->variadic, f->fx->nparams);   /* 必须在寄存器分配之前定池 */
    for(int i=0;i<f->fx->nparams;i++){
        LocVar*v=loc_new(); v->name=f->fx->params[i]; v->ty=f->fx->ptypes[i]; v->scope=pscope;
        /* 语义类型取解析期登记的（C1-2：形参的说明符与声明符按构造给出）；取不到的（不透明类型名等）为空 */
        v->adt=(f->fx->ptypes_adt&&i<f->fx->nparams)?f->fx->ptypes_adt[i]:NULL;
        if(vol_param_of(f,i)&&v->adt) v->adt=type_apply_volatile(v->adt);
        int isarr=(v->adt&&type_kind(v->adt)==TY_ARRAY);   /* C2-f：语义版 */
        /* 形参同理：char 类形参必须在入口按 tryte 归一化，故落栈后用 LB/LBU 读回。
         * struct 形参按值传：入口从 aN（= 源地址）逐字拷进本地副本，之后它就是
         * 一个普通结构体局部变量 —— 修改与调用方完全隔离。 */
        v->spilled = isarr || is_char_t(v->adt) || (v->adt&&type_kind(v->adt)==TY_BOOL) || (v->adt&&type_kind(v->adt)==TY_BITINT) || struct_of(v->adt)!=NULL   /* C2-d */
                     || (v->adt&&type_kind(v->adt)==TY_TINT2) || (v->adt&&type_kind(v->adt)==TY_TBOOL)
                     || is_va_list_t(v->adt)    /* va_arg 需取 ap 的地址：必须落槽 */
                     || type_is_volatile(v->adt);
        /* 叶子函数没有调用会踩 a0-a7，形参可以直接留在它到达时的寄存器里，
           省掉 `ADDI sN, aM, 0` 这次搬运。池从 a_nparams 起，不会与它们冲突。 */
        if(!anycall&&!isarr&&!is_char_t(v->adt)&&!(v->adt&&type_kind(v->adt)==TY_BOOL)&&!struct_of(v->adt)&&!type_is_volatile(v->adt)&&i<8-abase){
            v->reg=10+abase+i; reg_take(v->reg);
        }
    }
    VmtEntry *vent[16]; int vhid[16][9]; int vmv[16]; int nvent=0;
    for(int vi=0;vi<SYM.NVMT&&nvent<16;vi++) if(SYM.VMT[vi].fn==f){
        int idx=SYM.VMT[vi].idx;
        if(idx>=0&&idx<CG.NLOC&&SYM.VMT[vi].ndims>0){
            CG.LOC[idx].is_vmt=1; CG.LOC[idx].vmt_elem=SYM.VMT[vi].elem;   /* 语义类型已在形参登记处给出 */
            VmtVar *vv=&CG.VMTV[CG.NVMTV]; vv->var_idx=idx; vv->ndims=SYM.VMT[vi].ndims;
            for(int d=0;d<=SYM.VMT[vi].ndims;d++){
                LocVar*h=loc_new(); h->name=strdup("__vmt_stride");
                h->ty="int"; h->adt=slot_int_t(); h->spilled=1; h->scope=pscope;
                vhid[nvent][d]=CG.NLOC-1;
            }
            vent[nvent]=&SYM.VMT[vi]; vmv[nvent]=CG.NVMTV; CG.NVMTV++; nvent++;
        }
    }
    if(f->fx->variadic){ LocVar*vb=loc_new(); vb->name="__argbase"; vb->ty="int"; vb->adt=type_basic(CX.types,TY_INT); vb->spilled=1; vb->scope=pscope; }
    CG.FUNC_SRET_LOC=-1;
    if(CG.FUNC_SRET){ LocVar*vb=loc_new(); vb->name="__sretptr"; vb->ty="int*"; vb->adt=type_ptr(CX.types,slot_int_t(),0); vb->spilled=1; vb->scope=pscope;
                   CG.FUNC_SRET_LOC=CG.NLOC-1; }   /* 必须排在形参之后：下面按 LOC[i] 索引形参 */
    collect_decls(f->fx->fbody,pscope);
    CG.CUR_SCOPE=pscope;
    /* __tint2 局部强制落槽（2026-11-23 C2 方案 A）：存取即窄化语义只在
       SW4/LW4 路径上，寄存器驻留值会绕过截断/符号扩展（x=4000000000
       寄存器驻留直比 513215599 失败实证）——与 char/struct 同款处理 */
    for(int i=0;i<CG.NLOC;i++)
      if(!CG.LOC[i].is_static && !CG.LOC[i].spilled && ((CG.LOC[i].adt&&type_kind(CG.LOC[i].adt)==TY_TINT2) || (CG.LOC[i].adt&&type_kind(CG.LOC[i].adt)==TY_TBOOL)   /* C3：kind 判定 */
                                                   || (CG.LOC[i].adt&&type_kind(CG.LOC[i].adt)==TY_BITINT)))
        CG.LOC[i].spilled=1;   /* 存取即窄化口径：tint2/tbool 必经 LW4|LB / SW4|SB */
    for(int i=0;i<CG.NLOC;i++){
        if(CG.LOC[i].is_static) continue;                                /* 全局存储，不占帧/寄存器 */
        if(CG.LOC[i].spilled){
            if(CG.LOC[i].reg>0){ CG.USEDREG[CG.LOC[i].reg]=0; CG.LOC[i].reg=0; }   /* 取址后已落栈，归还寄存器 */
            continue;
        }
        if(CG.LOC[i].reg>0) continue;                                    /* 形参已就地占用 a 寄存器 */
        int r=reg_alloc_persistent();
        if(r<0) CG.LOC[i].spilled=1; else CG.LOC[i].reg=r;
    }
    int spill=0;
    for(int i=0;i<CG.NLOC;i++) if(!CG.LOC[i].is_static&&CG.LOC[i].spilled){
        if(!CG.LOC[i].adt&&!CG.LOC[i].is_vla){   /* C2-f：stride 语义化后 NULL adt 会静默算 0 造成槽别名 */
            fprintf(stderr,"internal: spilled local '%s' has no semantic type\n",CG.LOC[i].name);
            exit(1);
        }
        CG.LOC[i].off=spill;
        spill += CG.LOC[i].is_vla ? 18 + 9*(CG.LOC[i].vla_ndims+1) : (int)type_size(CG.LOC[i].adt);
    }
    /* 位运算/移位不再占任何 callee-saved 工作寄存器（2026-11-22 本征直发，
       方案 A 的 s7-s11 + s2-s6/s1 抢占机制退役）——工作寄存器需求归零。 */
    /* 大常量预装到空闲的 callee-saved 寄存器（仅叶子函数：那里 s 系是空的） */
    CG.CC_N=0;
    int fslot=collect_fn_consts(f->fx->fbody,1);
    if(!CG.PP_SAVED&&CG.CC_N>0){
        static int scout[6]={9,22,23,24,25,26};
        int got=0;
        for(int i=0;i<6&&got<CG.CC_N;i++)
            if(!CG.USEDREG[scout[i]]){ CG.USEDREG[scout[i]]=1; CG.CC_R[got++]=scout[i]; }
        CG.CC_N=got;                       /* 寄存器不够就少缓存几个 */
    } else CG.CC_N=0;
    /* 收集实际用到的、需要保存的寄存器（caller-saved 池无需保存） */
    int sregs[16],ns=0;
    if(CG.PP_SAVED){
        for(int k=0;k<CG.reg_pool_n;k++) if(CG.USEDREG[CG.PP_POOL[k]]) sregs[ns++]=CG.PP_POOL[k];
    } else {
        for(int k=0;k<CG.CC_N;k++) sregs[ns++]=CG.CC_R[k];   /* 常量缓存用的 s 寄存器同样要存 */
    }
    /* U2：只有本函数确有同类型浮点四则时才预留 F raw 搬运槽——整数函数帧布局
     * 逐字节不变（沿用 U1-0 的零漂移纪律）。每槽 9 tryte，TRV_FVAL_CAP 槽对应
     * facq 的 8 个 freg 虚拟号；槽号按分配深度递增，嵌套算术互不覆盖。
     * fspill>0 也算 need_frame：叶子函数原本无帧，但 F 搬运必须有 s0 相对槽。 */
    int fspill = fslot ? TRV_FVAL_CAP*9 : 0;
    int need_frame = hascall || spill>0 || ns>0 || fspill>0;
    if(getenv("TRV_DUMP_CC")) fprintf(stderr,"[cc] %s: CC_N=%d ns=%d spill=%d hascall=%d need_frame=%d\n",f->s,CG.CC_N,ns,spill,hascall,need_frame);
    /* 帧布局: s0 = 原sp+18; 原sp[0]=old fp, [9]=ra; saved s 寄存器从 s0+0 起;
     * spill 在 saved 之后，F 搬运槽在 spill 之后，跨调用区再在其后。
     * sp 抬升量须覆盖到 CSAVE/SRET/ARG 全顶部。 */
    int savbase=0;
    int spillbase=ns*9;
    CG.FSPILL_OFF = fspill ? spillbase + spill : -1;   /* spill 之后、跨调用区之前 */
    /* 跨调用区：TPOOL_CAP 个临时保存槽（按深度索引）+ 8 个实参暂存槽 */
    CG.CSAVE_OFF = spillbase + spill + fspill;
    CG.ARG_OFF   = CG.CSAVE_OFF + TPOOL_CAP*9;
    int narg_slots = 8; { int ma=max_args(f->fx->fbody); if(ma>narg_slots) narg_slots=ma+2; }
    int arg_maxd=0; call_argblk_walk(f->fx->fbody,0,&arg_maxd);
    int argsz=narg_slots*9; CG.ARG_SZ=argsz;
    /* sret 缓冲跟在实参暂存区之后：每个返回 struct 的调用点各占一块。 */
    /* 无签名的函数指针调用检查与 sret 缓冲编号共用一遍 AST（W2.4-③b，替代独立 sret_slot_walk）；
     * 除调用返回缓冲外，复合字面量 (TYPE){...} 的匿名临时缓冲也在此分配。 */
    int sret_bytes=0;
    untyped_agg_walk(f->fx->fbody,f->fx->ret_adt,0,&sret_bytes,1);
    /* 无调用的叶子函数：实参暂存区/跨调用区不存在，sret/compound
     * 缓冲直接从 CSAVE_OFF 起（不必留 ARG 区） */
    CG.SRET_BASE = hascall ? (CG.ARG_OFF + (arg_maxd+1)*argsz) : CG.CSAVE_OFF;
    int call_bytes = (hascall ? (TPOOL_CAP*9 + (arg_maxd+1)*argsz) : 0) + sret_bytes;
    int framesize=18+ns*9+spill+fspill+call_bytes;   /* sp 抬到帧顶（含 F 搬运槽） */
    /* M3-3c 三态：-1 = 本函数无栈帧（need_frame 假，s0 相对访问不存在）；>0 = 帧大小。
       未封块时 RecBlock.frame 保持 0（层 2 报 PARTIAL）。 */
    CG.CUR_FRAME = need_frame ? framesize : -1;
    if(need_frame){
        emit_ldst("SW", 8, 0, 2);
        if(hascall) emit_ldst("SW", 1, 9, 2);    /* 叶子函数不调别人，ra 不会被覆盖 */
        emit_ri("ADDI", FP, SP, 18);
        for(int k=0;k<ns;k++) emit_ldst("SW", sregs[k], savbase+k*9, 8);
        if(framesize>0){
            if(framesize<=1093) emit_ri("ADDI", SP, SP, framesize);   /* 小帧一步到位 */
            else { load_imm(SCRATCH,framesize); emit_rr("ADD", SP, SP, SCRATCH); }
        }
    }
    if(getenv("TRV_DUMP_LOC")) for(int i=0;i<CG.NLOC;i++)
        fprintf(stderr,"[loc] %-8s ty=%-10s sp=%d off=%d reg=%d\n",CG.LOC[i].name,CG.LOC[i].ty,CG.LOC[i].spilled,CG.LOC[i].off,CG.LOC[i].reg);
    /* spill 偏移改为相对 s0 */
    if(need_frame) for(int i=0;i<CG.NLOC;i++) if(CG.LOC[i].spilled) CG.LOC[i].off += spillbase;
    /* 步长槽的最终偏移在这里才定：此前在 spillbase 调整之前就拷进 VmtVar，叶函数
       spillbase=0 看不出来，非叶函数全部下移 ns*9——stride[1] 正好写进同函数的
       形参槽（形参当场被踩，p3 探针 VM −20 / 宿主 0，c50272c 起即如此）。 */
    for(int vi=0;vi<nvent;vi++){
        VmtVar *vv=&CG.VMTV[vmv[vi]];
        for(int d=0;d<=vent[vi]->ndims;d++)
            vv->stride_off[d]=CG.LOC[vhid[vi][d]].off;
    }
    /* 变参函数：参数块基址在 t6，存入隐藏槽供 va_start/va_arg 使用 */
    if(f->fx->variadic){ LocVar*vb=findloc("__argbase");
        if(vb){ store_off(31, 8, vb->off, slot_int_t()); } }
    /* sret：a0 是调用方给的返回缓冲地址。后面的参数拷贝只用临时寄存器，不碰 a0。 */
    if(CG.FUNC_SRET){ store_off(10, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t()); }
    CG.TDN=0;
    /* 参数寄存器窗口：sret 占掉 a0，只剩 a1..a7。多出来的从参数块 t6 + i*9 取
     * （块内索引不随 sret 平移，与调用方的存放位置一一对应）。 */
    for(int i=8-abase;i<f->fx->nparams;i++){
        LocVar*v=&CG.LOC[i];
        int r=tacq(); load_off(r, 31, i*9, slot_int_t());
        if(struct_of(v->adt)){                   /* 块里放的是源地址：拷进本地副本 */
            int dst=tacq();
            addr_add_off(dst, 8, v->off);
            copy_words(dst,r,(long long)type_size(v->adt));   /* C2-c */
        }
        else if(v->spilled) store_off(r,8,v->off,v->adt);
        else emit_ri("ADDI", v->reg, r, 0);
        CG.TDN=0;
    }
    for(int i=0;i<CG.CC_N;i++) load_imm128(CG.CC_R[i],(tri_wide)CG.CC_V[i]);   /* 大常量只装一次 */
    /* 参数装载（在帧建立后） */
    CG.TDN=0;
    for(int i=0;i<f->fx->nparams&&i<8-abase;i++){
        LocVar*v=&CG.LOC[i];
        if(struct_of(v->adt)){
            /* 按值传参：aN 里是源地址，逐字拷进本地副本后就是普通结构体局部变量，
             * 之后的成员读写与取址全都走既有路径，调用方完全看不到这里的变化。 */
            int dst=tacq(), src=tacq();
            addr_add_off(dst, 8, v->off);
            emit_ri("ADDI", src, 10+i+abase, 0);
            copy_words(dst,src,(long long)type_size(v->adt));   /* C2-c */
            CG.TDN=0;
        }
        else if(v->spilled){
            /* 形参落栈时也按类型写：char 形参用 SB 把入参截到 1 tryte，
             * 后续 LB/LBU 读回时符号性才与 C 一致；__tint2 形参同理——
             * SW4 把入参截/符号化到 20-trit（实参寄存器传的是全宽词，
             * 不截则 callee 读到未窄化值）。 */
            if(is_char_t(v->adt) || (v->adt&&type_kind(v->adt)==TY_BOOL) || (v->adt&&type_kind(v->adt)==TY_TINT2) || (v->adt&&type_kind(v->adt)==TY_TBOOL) || (v->adt&&type_kind(v->adt)==TY_BITINT)){   /* C2-f */
                int r=tacq(); emit_ri("ADDI", r, 10+i+abase, 0);
                store_off(r,8,v->off,v->adt); CG.TDN=0;
            } else { store_off(10+i+abase, 8, v->off, v->adt); }
        }
        else if(v->reg!=10+abase+i) emit_ri("ADDI", v->reg, 10+i+abase, 0);
    }
    CG.TDN=0;
    /* 表达式临时池扩展：7 个固定槽 + 当前函数未被局部/形参占用的 a0-a7。
     * 非叶函数的形参已迁到 s 系，a 系在体内空闲；叶函数的 a 系被
     * 形参/局部占用，只补 USEDREG 为空的。调用点会保存全部活跃临时。 */
    CG.TN=7;
    for(int r=10;r<18;r++) if(!CG.USEDREG[r] && CG.TN<TPOOL_CAP) CG.TPOOL[CG.TN++]=r;
    /* VMT 形参：等所有形参落位后按内层→外层求值维度，写每层 stride 槽。 */
    for(int vi=0;vi<nvent;vi++){
        VmtVar *vv=&CG.VMTV[vmv[vi]];
        int nd=vent[vi]->ndims;
        int a=tacq(); load_imm(a,vent[vi]->elem);
        store_off(a,8,vv->stride_off[nd],slot_int_t()); CG.TDN=0;
        for(int l=nd-1;l>=0;l--){
            int d;
            if(vent[vi]->stat[l]>=0){ d=tacq(); load_imm(d,vent[vi]->stat[l]); }
            else d=eval(vent[vi]->dim[l]);
            int acc=tacq();
            load_off(acc,8,vv->stride_off[l+1],slot_int_t());
            emit_rr("MUL", acc, acc, d);
            store_off(acc,8,vv->stride_off[l],slot_int_t());
            CG.TDN=0;
        }
    }
    CG.TY_ANNOT=1;                          /* B6：本函数体生成期间记忆化表达式类型 */
    { const char *hx=getenv("TRV_HIR_EXPR");
      /* W2.3（2026-12-22）：默认启用 C 前端 IR 路径；TRV_HIR_EXPR=0 显式回退旧路径（逃生舱）。
       * DEF-HIR-SWITCH-01 保留：显式 "0" 必须真的走旧路径（双轨对比的 mode 0 不能与 IR 同路）。
       * W2.3 默认开闸暴露 VMT（运行期数组形参步长表）HIR 发射未实现（tests/cc_vmt_param /
       * vla_dual 静默错值）：有 VMT 元数据的函数整函数回退旧路径。 */
      int hvmt=0;
      for(int vmi=0;vmi<SYM.NVMT;vmi++) if(SYM.VMT[vmi].fn==f){ hvmt=1; break; }
      /* 返回类型：int / 指针按字标量走（见 hir_scalar_word）；void 函数本片也进双轨——
       * 旧路径对无值 return 发的是「ADDI 10,ZERO,0 + 尾声跳转」，IR 侧逐条镜像。
       * sret / 位宽返回 / _Bool 返回仍回退（各自的返回协议不同）。 */
      int hbase = !hvmt && !(hx && !strcmp(hx,"0")) && !f->fx->variadic
                  && CG.FUNC_RET_ADT
                  && (hir_scalar_word(CG.FUNC_RET_ADT)||type_kind(CG.FUNC_RET_ADT)==TY_VOID
                      ||hirl_is_rec(CG.FUNC_RET_ADT))
                  && !CG.FUNC_RET_BITW;
      int hsc=CG.CUR_SCOPE;                 /* 与 gen_stmt 的 N_BLOCK 切换同步：局部变量在块作用域里 */
      int hdid=0;                           /* 本函数是否走 IR（按函数计数，防整文件口径掩盖回退） */
      if(hbase&&f->fx->fbody) ast_annot_stmt(f->fx->fbody,CG.CUR_SCOPE);   /* W2.4-①b：显式类型预标注 */
      if(hbase&&f->fx->fbody&&f->fx->fbody->k==N_BLOCK&&f->fx->fbody->scope)
          CG.CUR_SCOPE=f->fx->fbody->scope;
      if(hbase&&hir_tree_ok(f->fx->fbody,0)){
          /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：准入放行后 lowering 仍可能失败——整函数回退旧路径，
           * 按回退计数；STATS 下多打一行 HIRFB <函数名>，把这种不一致与准入拒收分开。 */
          hdid=gen_tree_body_via_hir(f->fx->fbody);
          if(getenv("TRV_HIR_EXPR_STATS")){
              TRV_HIR_FN_TOTAL++;
              if(hdid) TRV_HIR_FN_IR++;
              else fprintf(stderr,"HIRFB %s\n",f->s);
          }
          if(!hdid) gen_stmt(f->fx->fbody);
      }
      else {
          if(getenv("TRV_HIR_EXPR_STATS")) TRV_HIR_FN_TOTAL++;
          gen_stmt(f->fx->fbody);
      }
      if(getenv("TRV_HIR_EXPR_STATS")) fprintf(stderr,"HIRFN %s %d\n",f->s,hdid);
      CG.CUR_SCOPE=hsc; }
    CG.TY_ANNOT=0;
    if(!ends_with_return(f->fx->fbody)) emit_ri("ADDI", 10, ZERO, 0);   /* 仅兜底路径需要 */
    lbl(CG.FUNC_EPILOGUE);
    if(need_frame){
        for(int k=0;k<ns;k++) emit_ldst("LW", sregs[k], savbase+k*9, 8);
        if(hascall) emit_ldst("LW", 1, -9, 8);
        emit_ri("ADDI", SP, FP, -18);
        emit_ldst("LW", 8, 0, 2);
    }
    emit_jalr0(ZERO,RA);
}


/* ===================== X1-T0b：TRV_CPP_IR 的 Typed-HIR 模块消费者（RFC-M4-02）=====================
 * CONSUMER 侧（M3 领地）：trirv_cc --hir in.hir out.trv 读入 HIR 1 模块文本（生产者是 M4 的
 * cpp/c/cpp_ir_emit.c）。T0b 把 T0a 的单函数楔子扩为模块文本：
 *   STRUCT <tag> <is_union> <nfields> <fname>:<tytok>:<offset> ...
 *   STR <len> <hex>
 *   GLOB <name> <tytok> <size> <align> <hex>
 *   FUNC <name> <rettytok> <nparams> <variadic> <static>
 *   PARAM <i> <name>
 *   SLOT <i> <param|local> <tytok> <align> <name>
 *   NODE <id> <op> <sub> <tytok|-> <slot|-> <val> <a> <b> <c> [<name|-> [<nargs> <arg0> ...]]
 *   ROOT <id>
 *   ENDFUNC
 *   END
 * 兼容 T0a 单函数文本（无 PARAM/END、NODE 10 字段）。类型 token 可递归：void/int/char/schar/
 * uchar/bool/ptr（=int*，兼容 T0a）/ptr(<ty>)/const(<ty>)/struct(<tag>)/union(<tag>)/array(<n>,<ty>)。
 * 装载即逐函数调 hir_verify（最小真实现 T1–T5/T9/T10，见 cc/hir.c）；违规非零退出、不写产物。
 * 打印 HIRCONS fns=<n> nodes=<m> 供 tests/cpp_ir_dual.py 的防真空断言核对。
 * 自举子集：纯 ISO C、无变长数组、无二元位运算、函数 ≤500 行。 */
static int HIR_INPUT_MODE = 0;            /* 1 = 本轮是 --hir 输入模式（lower_function_now 走 gen_func_hir） */
static int HIR_STR_BASE = 0;              /* 本模块首条 STR 在合并 STRSEG 里的下标（__strh_<k> 解析用） */
static int HIR_TOTAL_NODES = 0;

typedef struct HirlStr { int len; char *hex; } HirlStr;
typedef struct HirlStructEnt { char *tag; Type *ty; int is_union; int complete; } HirlStructEnt;
struct HirlRec {
    char *name;
    Type *ret_adt;
    HirFunction hfn;
    HirCtx *hc;
    char **slot_names;
    char **pnames;
    char **ptypes;
    Type **ptys;
    int nparams, variadic, is_static;
    HirNode **nodes;
    int nnode, capnode;
    int got_root;
    int *edge_from;      /* NODE 下标 → 它的子节点号在 child[] 里的区段起点；末尾多一格放哨兵 */
    int *child;          /* 子节点号（a、b、c、CALL 实参），按下标连续存放 */
    int nchild, capchild, capfrom;
};

/* ---- RFC-M4-04 符号表函数条目访问器（内部，不改 HIR/ABI 契约）---- */
static HirlRec *HIR_RECS = NULL;
static int HIR_NREC = 0, HIR_CAPREC = 0;
static HirlStr *HIR_STRS = NULL;
static int HIR_NSTR = 0, HIR_CAPSTR = 0;
static HirlStructEnt *HIR_STRUCTS = NULL;
static int HIR_NSTRUCT = 0, HIR_CAPSTRUCT = 0;

static char *symfn_name(int i){
    return (i >= 0 && i < SYM.NFN) ? SYM.FNS[i].name : NULL;
}
static Node *symfn_ast(int i){
    return (i >= 0 && i < SYM.NFN) ? SYM.FNS[i].ast : NULL;
}
static HirlRec *symfn_hr(int i){
    if(i < 0 || i >= SYM.NFN || SYM.FNS[i].kind != SYMFN_HIR) return NULL;
    if(SYM.FNS[i].hr_ix < 0 || SYM.FNS[i].hr_ix >= HIR_NREC) return NULL;
    return &HIR_RECS[SYM.FNS[i].hr_ix];
}
static int symfn_nparams(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->nparams : 0; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->nparams : 0;
}
static int symfn_variadic(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->variadic : 0; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->variadic : 0;
}
static int symfn_is_static(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->is_static : 0; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->is_static : 0;
}
static Type *symfn_ret_adt(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->ret_adt : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->ret_adt : NULL;
}
static char *symfn_rettype(int i){
    if(i < 0 || i >= SYM.NFN || SYM.FNS[i].kind == SYMFN_HIR) return NULL;
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->rettype : NULL;
}
static Type **symfn_ptypes_adt(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->ptys : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->ptypes_adt : NULL;
}
static char **symfn_ptypes(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->ptypes : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->ptypes : NULL;
}
static char **symfn_params(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->pnames : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->params : NULL;
}
static int symfn_has_fbody(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr && hr->hfn.body != NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx && SYM.FNS[i].ast->fx->fbody != NULL;
}
static int symfn_add_ast(Node *f, int kind){
    int i = SYM.NFN;
    SymFn *e;
    SYM.FNS = (SymFn *)grow(SYM.FNS, &SYM.CAPFN, SYM.NFN, sizeof(SymFn));
    e = &SYM.FNS[SYM.NFN++];
    e->kind = kind;
    e->name = f->s;
    e->ast = f;
    e->hr_ix = -1;
    return i;
}
static int symfn_add_hir(HirlRec *hr, int hr_ix){
    int i = SYM.NFN;
    SymFn *e;
    SYM.FNS = (SymFn *)grow(SYM.FNS, &SYM.CAPFN, SYM.NFN, sizeof(SymFn));
    e = &SYM.FNS[SYM.NFN++];
    e->kind = SYMFN_HIR;
    e->name = hr->name;
    e->ast = NULL;
    e->hr_ix = hr_ix;
    return i;
}


/* 在 argv 里剥掉一个开关（flags 可多处出现），返回是否出现；argc 相应减小。 */
static int hirl_flag_strip(int *argc, char **argv, const char *flag){
    int i, k, found = 0;
    for(i = 1; i < *argc; i++){
        if(!strcmp(argv[i], flag)){
            found = 1;
            for(k = i; k < *argc - 1; k++) argv[k] = argv[k + 1];
            (*argc)--;
            i--;
        }
    }
    return found;
}

/* 行切词：按空格/制表符切成 token（返回个数，最多 maxt）。 */
static int hirl_split(char *line, char *tok[], int maxt){
    int n = 0;
    char *p = line;
    while(*p && n < maxt){
        while(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if(!*p) break;
        tok[n++] = p;
        while(*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        if(*p) *p++ = 0;
    }
    return n;
}

/* 十进制有符号整数解析（自举链接单元没有 strtoll/strtol；T0b 数值小）。 */
static int hirl_num(const char *s, long long *out){
    int neg = 0, any = 0;
    long long v = 0;
    if(!s || !*s) return 0;
    if(*s == '-'){ neg = 1; s++; }
    for(; *s; s++){
        int d;
        if(*s < '0' || *s > '9') return 0;
        d = *s - '0';
        if(v > (9223372036854775807LL - d) / 10) return 0;
        v = v * 10 + d;
        any = 1;
    }
    if(!any) return 0;
    *out = neg ? -v : v;
    return 1;
}

static int hirl_hexval(int c){
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hirl_hex_ok(const char *h, int len){
    int k;
    for(k = 0; k < len * 2; k++)
        if(hirl_hexval((unsigned char)h[k]) < 0) return 0;
    return h[k] == 0;
}

static void hirl_verify_sink(void *sink, const char *msg){
    (void)sink;
    fprintf(stderr, "trirv_cc: --hir 校验：%s\n", msg);
}

/* ---- 类型 token 解析（递归）---- */
static Type *hirl_struct_type(const char *tag, int is_union){
    int i;
    Type *t;
    for(i = 0; i < HIR_NSTRUCT; i++)
        if(!strcmp(HIR_STRUCTS[i].tag, tag)) return HIR_STRUCTS[i].ty;
    t = type_struct_incomplete(CX.types, tag, is_union);
    if(!t) return NULL;
    GROW(HIR_STRUCTS, HIR_CAPSTRUCT, HIR_NSTRUCT, HirlStructEnt);
    HIR_STRUCTS[HIR_NSTRUCT].tag = strdup(tag);
    HIR_STRUCTS[HIR_NSTRUCT].ty = t;
    HIR_STRUCTS[HIR_NSTRUCT].is_union = is_union;
    HIR_STRUCTS[HIR_NSTRUCT].complete = 0;
    HIR_NSTRUCT++;
    return t;
}

static int hirl_ty_name(const char *s, int *pos, char *buf, int cap){
    int k = 0;
    while(s[*pos]){
        int c = s[*pos];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
              || (c >= '0' && c <= '9') || c == '_';
        if(!ok) break;
        if(k >= cap - 1) return 0;
        buf[k++] = (char)c;
        (*pos)++;
    }
    if(k == 0) return 0;
    buf[k] = 0;
    return 1;
}

static int hirl_ty_parse(const char *s, int *pos, Type **out){
    char name[128];
    if(!hirl_ty_name(s, pos, name, (int)sizeof name)) return 0;
    if(!strcmp(name, "void")){ *out = type_basic(CX.types, TY_VOID); return *out != NULL; }
    if(!strcmp(name, "int")){ *out = type_basic(CX.types, TY_INT); return *out != NULL; }
    if(!strcmp(name, "char")){ *out = type_basic(CX.types, TY_CHAR); return *out != NULL; }
    if(!strcmp(name, "schar")){ *out = type_basic(CX.types, TY_SCHAR); return *out != NULL; }
    if(!strcmp(name, "uchar")){ *out = type_basic(CX.types, TY_UCHAR); return *out != NULL; }
    if(!strcmp(name, "bool")){ *out = type_basic(CX.types, TY_BOOL); return *out != NULL; }
    if(!strcmp(name, "ptr")){
        if(s[*pos] == '('){
            Type *inner = NULL;
            (*pos)++;
            if(!hirl_ty_parse(s, pos, &inner)) return 0;
            if(s[*pos] != ')') return 0;
            (*pos)++;
            *out = type_ptr(CX.types, inner, 0);
            return *out != NULL;
        }
        *out = type_ptr(CX.types, type_basic(CX.types, TY_INT), 0);
        return *out != NULL;
    }
    if(!strcmp(name, "const")){
        Type *inner = NULL;
        if(s[*pos] != '(') return 0;
        (*pos)++;
        if(!hirl_ty_parse(s, pos, &inner)) return 0;
        if(s[*pos] != ')') return 0;
        (*pos)++;
        *out = type_qualified(CX.types, inner, TQ_CONST);
        return *out != NULL;
    }
    if(!strcmp(name, "struct") || !strcmp(name, "union")){
        char tag[128];
        int k = 0;
        int isu = (name[0] == 'u');
        if(s[*pos] != '(') return 0;
        (*pos)++;
        while(s[*pos] && s[*pos] != ')' && k < (int)sizeof tag - 1)
            tag[k++] = s[(*pos)++];
        tag[k] = 0;
        if(s[*pos] != ')' || k == 0) return 0;
        (*pos)++;
        *out = hirl_struct_type(tag, isu);
        return *out != NULL;
    }
    if(!strcmp(name, "array")){
        long long len = 0;
        int any = 0;
        Type *inner = NULL;
        if(s[*pos] != '(') return 0;
        (*pos)++;
        while(s[*pos] >= '0' && s[*pos] <= '9'){
            len = len * 10 + (s[*pos] - '0');
            any = 1;
            (*pos)++;
        }
        if(!any || s[*pos] != ',') return 0;
        (*pos)++;
        if(!hirl_ty_parse(s, pos, &inner)) return 0;
        if(s[*pos] != ')') return 0;
        (*pos)++;
        *out = type_array(CX.types, inner, len, 0);
        return *out != NULL;
    }
    return 0;
}

static int hirl_tytok(const char *s, Type **out){
    int pos = 0;
    Type *t = NULL;
    if(!strcmp(s, "-")){ *out = NULL; return 1; }
    if(!hirl_ty_parse(s, &pos, &t)) return 0;
    if(s[pos] != 0) return 0;
    *out = t;
    return 1;
}

/* ---- 模块级行：STRUCT / STR / GLOB ---- */
/* 完整的对象类型（可作字段/槽/返回值）：非 void、非函数。结构体/联合看 complete 标志——空结构体
 * （`struct X {}`）尺寸是 0 但完整，C 路径照样给它开槽（2026-12-18 X1-T0b-2 全语料扫描：test55 的
 * 模板特化类是空类，按「尺寸非 0」判会误拒）；其余种类未完成的尺寸为 0。 */
static int hirl_obj_ty_ok(Type *t){
    TypeKind k;
    TypeStruct *sd;
    if(!t) return 0;
    k = type_kind(t);
    if(k == TY_VOID || k == TY_FUNC || k == TY_ERROR) return 0;
    if(k == TY_STRUCT || k == TY_UNION){ sd = type_struct_info(t); return sd && sd->complete; }
    return type_size(t) != 0;
}

static int hirl_struct_line(char *tok[], int n){
    long long nu = 0, nf = 0;
    int i, j, is_union;
    Type *st = NULL;
    TypeStruct *sd;
    TypeField *fs;
    if(n < 4 || !hirl_num(tok[2], &nu) || !hirl_num(tok[3], &nf)) return 0;
    if(nf < 0 || nf > 256 || n != 4 + (int)nf) return 0;
    is_union = nu != 0;
    st = hirl_struct_type(tok[1], is_union);
    if(!st) return 0;
    for(i = 0; i < HIR_NSTRUCT; i++)
        if(HIR_STRUCTS[i].ty == st){
            if(HIR_STRUCTS[i].complete) return 0;
            break;
        }
    fs = calloc((size_t)(nf ? nf : 1), sizeof(TypeField));
    if(!fs) return 0;
    for(i = 0; i < (int)nf; i++){
        char *p = tok[4 + i];
        char *c1 = strchr(p, ':');
        char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
        long long off = 0;
        Type *ft = NULL;
        if(!c1 || !c2){ free(fs); return 0; }
        *c1 = 0; *c2 = 0;
        if(!hirl_tytok(c1 + 1, &ft) || !hirl_obj_ty_ok(ft)){ free(fs); return 0; }
        if(!hirl_num(c2 + 1, &off) || off < 0){ free(fs); return 0; }
        for(j = 0; j < i; j++)
            if(!strcmp(fs[j].name, p)){ free(fs); return 0; }
        fs[i].name = strdup(p);
        fs[i].type = ft;
        fs[i].offset = (unsigned)off;
        fs[i].bit_pos = 0;
        fs[i].bit_size = 0;
    }
    if(!type_struct_complete(CX.types, st, fs, (int)nf)){ free(fs); return 0; }
    /* 补全会按自然对齐重排偏移：文本给的偏移必须与之一致，否则文本与内存布局说的是两回事 */
    sd = type_struct_info(st);
    for(i = 0; i < (int)nf; i++)
        if(!sd || sd->fields[i].offset != fs[i].offset){ free(fs); return 0; }
    for(i = 0; i < HIR_NSTRUCT; i++)
        if(HIR_STRUCTS[i].ty == st) HIR_STRUCTS[i].complete = 1;
    free(fs);
    return 1;
}

static int hirl_str_line(char *tok[], int n){
    long long len = 0;
    if(n != 3 || !hirl_num(tok[1], &len) || len < 0 || len > 1000000) return 0;
    if(!hirl_hex_ok(tok[2], (int)len)) return 0;
    GROW(HIR_STRS, HIR_CAPSTR, HIR_NSTR, HirlStr);
    HIR_STRS[HIR_NSTR].len = (int)len;
    HIR_STRS[HIR_NSTR].hex = strdup(tok[2]);
    HIR_NSTR++;
    return 1;
}

static int hirl_glob_line(char *tok[], int n){
    long long sz = 0, al = 0;
    Type *adt = NULL;
    Global *g;
    if(n != 6 || !hirl_num(tok[3], &sz) || !hirl_num(tok[4], &al)) return 0;
    if(sz < 0 || al < 0) return 0;
    if(!hirl_tytok(tok[2], &adt) || !adt) return 0;
    if(global_find(tok[1])) return 0;
    if(sz == 0){ if(strcmp(tok[5], "-")) return 0; }
    else if(!hirl_hex_ok(tok[5], (int)sz)) return 0;
    g = global_add(tok[1], NULL, (int)sz, NULL, adt);   /* 只带语义类型；类型串留空 */
    if(!g) return 0;
    g->ext_size = (int)sz;
    if(al > 0) g->align = (int)al;
    GROW(CG.TVO_GNAME, CG.CAPTGN, CG.NTG, sizeof(char*));
    GROW(CG.TVO_GHEX, CG.CAPTGH, CG.NTG, sizeof(char*));
    CG.TVO_GNAME[CG.NTG] = strdup(tok[1]);
    CG.TVO_GHEX[CG.NTG] = strdup(tok[5]);
    CG.NTG++;
    return 1;
}

/* ---- 函数体记录：FUNC / PARAM / SLOT / NODE / ROOT / ENDFUNC ---- */
static int hirl_func_line(HirlRec *rec, char *tok[], int n){
    long long np = 0, va = 0, st = 0;
    Type *rt = NULL;
    if(n != 6 || !hirl_num(tok[3], &np) || !hirl_num(tok[4], &va) || !hirl_num(tok[5], &st)) return 0;
    if(np < 0 || np > 32 || va != 0) return 0;
    if(!hirl_tytok(tok[2], &rt) || !rt) return 0;
    if(type_kind(rt) != TY_VOID && (type_kind(rt) == TY_ARRAY || !hirl_obj_ty_ok(rt))) return 0;
    memset(rec, 0, sizeof *rec);
    rec->name = strdup(tok[1]);
    rec->ret_adt = rt;
    rec->nparams = (int)np;
    rec->variadic = (int)va;
    rec->is_static = st != 0;
    rec->hfn.name = rec->name;
    rec->hfn.fty = NULL;
    rec->hfn.is_static = rec->is_static;
    rec->hc = hir_ctx_new(CX.types);
    if(!rec->hc) return 0;
    rec->pnames = calloc((size_t)(np ? np : 1), sizeof(char*));
    rec->ptys = calloc((size_t)(np ? np : 1), sizeof(Type*));
    rec->ptypes = calloc((size_t)(np ? np : 1), sizeof(char*));
    if(!rec->pnames || !rec->ptys || !rec->ptypes) return 0;
    return 1;
}

static int hirl_param_line(HirlRec *rec, char *tok[], int n){
    long long idx = 0;
    int i;
    if(!rec || n != 3 || !hirl_num(tok[1], &idx)) return 0;
    if(idx < 0 || idx >= rec->nparams) return 0;
    if(rec->pnames[idx]) return 0;
    for(i = 0; i < rec->nparams; i++)
        if(rec->pnames[i] && !strcmp(rec->pnames[i], tok[2])) return 0;
    rec->pnames[idx] = strdup(tok[2]);
    return 1;
}

static int hirl_slot_line(HirlRec *rec, char *tok[], int n){
    long long idx = 0, al = 0;
    Type *st = NULL;
    int kind;
    if(!rec || n != 6 || !hirl_num(tok[1], &idx) || !hirl_num(tok[4], &al)) return 0;
    if(idx != rec->hfn.nslots) return 0;
    if(!strcmp(tok[2], "param")) kind = H_SLOT_PARAM;
    else if(!strcmp(tok[2], "local")) kind = H_SLOT_LOCAL;
    else return 0;
    if(!hirl_tytok(tok[3], &st) || !hirl_obj_ty_ok(st)) return 0;
    if(al <= 0 || al % (long long)type_align(st) != 0) return 0;
    if(kind == H_SLOT_PARAM){
        if(idx >= rec->nparams) return 0;
        rec->ptys[idx] = st;
        if(!rec->pnames[idx]) rec->pnames[idx] = strdup(tok[5]);
    } else {
        if(idx < rec->nparams) return 0;
    }
    if(hir_slot_new(&rec->hfn, st, kind, (int)al) < 0) return 0;
    rec->slot_names = realloc(rec->slot_names, sizeof(char*) * (size_t)(idx + 1));
    if(!rec->slot_names) return 0;
    rec->slot_names[idx] = strdup(tok[5]);
    return 1;
}

static int hirl_opcode(const char *s){
    if(!strcmp(s, "CONST")) return H_CONST;
    if(!strcmp(s, "SYM")) return H_SYM;
    if(!strcmp(s, "FRAME")) return H_FRAME;
    if(!strcmp(s, "LOCAL")) return H_LOCAL;
    if(!strcmp(s, "LOAD")) return H_LOAD;
    if(!strcmp(s, "INDEX")) return H_INDEX;
    if(!strcmp(s, "MEMBER")) return H_MEMBER;
    if(!strcmp(s, "BIN")) return H_BIN;
    if(!strcmp(s, "CADD") || !strcmp(s, "CSUB")) return H_BIN;   /* test66 小批：值位置复合赋值 */
    if(!strcmp(s, "UN")) return H_UN;
    if(!strcmp(s, "ICMP")) return H_ICMP;
    if(!strcmp(s, "CONV")) return H_CONV;
    if(!strcmp(s, "CALL")) return H_CALL;
    if(!strcmp(s, "SEQ")) return H_S_SEQ;
    if(!strcmp(s, "IF")) return H_S_IF;
    if(!strcmp(s, "LOOP")) return H_S_LOOP;
    if(!strcmp(s, "SWITCH")) return H_S_SWITCH;
    if(!strcmp(s, "CASE")) return H_S_CASE;
    if(!strcmp(s, "DEFAULT")) return H_S_DEFAULT;
    if(!strcmp(s, "BREAK")) return H_S_BREAK;
    if(!strcmp(s, "CONT")) return H_S_CONTINUE;
    if(!strcmp(s, "RETURN")) return H_S_RETURN;
    if(!strcmp(s, "STORE")) return H_S_STORE;
    if(!strcmp(s, "COPY")) return H_S_COPY;
    if(!strcmp(s, "INCDEC")) return H_INCDEC;
    if(!strcmp(s, "EVAL")) return H_S_EVAL;
    return -1;
}

static int hirl_cmp_sub(const char *s, int *ok){
    *ok = 1;
    if(!strcmp(s, "EQ")) return H_CMP_EQ;
    if(!strcmp(s, "NE")) return H_CMP_NE;
    if(!strcmp(s, "LT")) return H_CMP_LT;
    if(!strcmp(s, "LE")) return H_CMP_LE;
    if(!strcmp(s, "GT")) return H_CMP_GT;
    if(!strcmp(s, "GE")) return H_CMP_GE;
    *ok = 0;
    return 0;
}

static int hirl_un_sub(const char *s, int *ok){
    *ok = 1;
    if(!strcmp(s, "NEG")) return H_OP_NEG;
    if(!strcmp(s, "NOT")) return H_OP_NOT;
    if(!strcmp(s, "LNOT")) return H_OP_LNOT;
    *ok = 0;
    return 0;
}

static int hirl_conv_sub(const char *s, int *ok){
    *ok = 1;
    if(!strcmp(s, "NONE")) return H_CONV_NONE;
    if(!strcmp(s, "EXT")) return H_CONV_EXT;
    if(!strcmp(s, "TRUNC")) return H_CONV_TRUNC;
    if(!strcmp(s, "I2F")) return H_CONV_I2F;
    if(!strcmp(s, "F2I")) return H_CONV_F2I;
    if(!strcmp(s, "TRUTH")) return H_CONV_TRUTH;
    if(!strcmp(s, "PTRINT")) return H_CONV_PTRINT;
    *ok = 0;
    return 0;
}

static int hirl_node_sub(int op, const char *s, int *out){
    int ok = 0;
    long long v = 0;
    if(!strcmp(s, "-")){ *out = 0; return 1; }
    if(op == H_BIN){
        if(!strcmp(s, "-1")){ *out = -1; return 1; }
        if(!strcmp(s, "-2")){ *out = -2; return 1; }
        if(!strcmp(s, "CADD") || !strcmp(s, "-3")){ *out = -3; return 1; }   /* test66 小批：值位置复合赋值 */
        if(!strcmp(s, "CSUB") || !strcmp(s, "-4")){ *out = -4; return 1; }
        /* W2.2-S9：位运算表达式私有码（-5 与 / -6 或）与复合赋值 / 值位置普通赋值子码 */
        if(!strcmp(s, "TAND") || !strcmp(s, "-5")){ *out = -5; return 1; }
        if(!strcmp(s, "TOR") || !strcmp(s, "-6")){ *out = -6; return 1; }
        if(!strcmp(s, "ASSIGN") || !strcmp(s, "-7")){ *out = -7; return 1; }
        if(!strcmp(s, "XOR")){ *out = H_OP_XOR; return 1; }
        if(!strcmp(s, "SHL")){ *out = H_OP_SHL; return 1; }
        if(!strcmp(s, "SHR")){ *out = H_OP_SHR; return 1; }
        if(hirl_num(s, &v) && ((v <= -105 && v >= -112))){ *out = (int)v; return 1; }
        if(!strcmp(s, "ADD")){ *out = H_OP_ADD; return 1; }
        if(!strcmp(s, "SUB")){ *out = H_OP_SUB; return 1; }
        if(!strcmp(s, "MUL")){ *out = H_OP_MUL; return 1; }
        if(!strcmp(s, "DIV")){ *out = H_OP_DIV; return 1; }
        if(!strcmp(s, "REM")){ *out = H_OP_MOD; return 1; }
        if(!strcmp(s, "AND")){ *out = H_OP_AND; return 1; }
        if(!strcmp(s, "OR")){ *out = H_OP_OR; return 1; }
        return 0;
    }
    if(op == H_ICMP){ int r = hirl_cmp_sub(s, &ok); if(ok){ *out = r; return 1; } return 0; }
    if(op == H_UN){ int r = hirl_un_sub(s, &ok); if(ok){ *out = r; return 1; } return 0; }
    if(op == H_CONV){ int r = hirl_conv_sub(s, &ok); if(ok){ *out = r; return 1; } return 0; }
    if(op == H_S_LOOP){
        if(!strcmp(s, "WHILE")){ *out = H_LOOP_WHILE; return 1; }
        if(!strcmp(s, "DO")){ *out = H_LOOP_DO_WHILE; return 1; }
        return 0;
    }
    if(hirl_num(s, &v)){ *out = (int)v; return 1; }
    return 0;
}

/* 装载侧的形态检查：语句节点的子节点有无、私有编码的取值域。hir_verify 只管类型（T0a 最小集），
 * 结构在这里把关——越域的 sub、多余的子节点以前被静默接受（EVAL sub=3、DEFAULT 带常量都能编出产物；
 * 2026-12-18 X1-T0b-2 的畸形负例抓到）。取值域见 cc/hir.h「X1 HIR 1 模块文本契约」。 */
/* W2.2-S9：H_BIN 复合赋值私有子码（-3 += / -4 -= / -105..-112 其余算符）。 */
static int hirl_cbin_sub(int sub){
    return sub==-3||sub==-4||(sub<=-105&&sub>=-112);
}
static int hirl_shape_ok(const HirNode *n){
    int op = n->op, sub = n->sub;
    if(op < H_STMT_BASE){
        /* RFC-M4-03：H_INCDEC 的结构在装载面把关（sub=1 前置/2 后置、u.slot=±1） */
        if(op == H_INCDEC)
            return n->a != NULL && n->b == NULL && n->c == NULL
                && (sub == 1 || sub == 2) && (n->u.slot == 1 || n->u.slot == -1);
        /* test66 小批 + W2.2-S9：复合赋值（a/b 必有、u.slot=__cmpd 槽 ≥0）；值位置普通赋值
         * （sub=-7：a=左值地址节点、b=右值、ty=左值类型） */
        if(op == H_BIN && hirl_cbin_sub(sub))
            return n->a != NULL && n->b != NULL && n->c == NULL && n->u.slot >= 0
                && n->ty != NULL;
        if(op == H_BIN && sub == -2)
            return n->a != NULL && n->b == NULL && n->c == NULL;  /* rwcopy：a=源指针，b/c 空 */
        if(op == H_BIN && sub == -7)
            return n->a != NULL && n->b != NULL && n->c == NULL && n->ty != NULL;
        return 1;                                    /* 其余值节点由构造器保证 */
    }
    switch(op){
    case H_S_SEQ: return 1;                          /* 空链 = SEQ(NULL, NULL) */
    case H_S_IF: return n->a != NULL && n->b != NULL;
    case H_S_LOOP:                                   /* 条件恒非空（没有条件时写常量 1）；sub 只有两种循环形态 */
        return n->a != NULL && n->b != NULL && (sub == H_LOOP_WHILE || sub == H_LOOP_DO_WHILE);
    case H_S_SWITCH: return n->a != NULL && n->b != NULL;
    case H_S_CASE: return n->a != NULL && n->a->op == H_CONST && n->b != NULL && n->c == NULL;
    case H_S_DEFAULT: return n->a == NULL && n->b != NULL && n->c == NULL;
    case H_S_BREAK:
    case H_S_CONTINUE: return n->a == NULL && n->b == NULL && n->c == NULL;
    case H_S_RETURN: return n->b == NULL && n->c == NULL;
    case H_S_STORE: return n->a != NULL && n->b != NULL && (sub == 0 || sub == 1);
    case H_S_COPY: return n->a != NULL && n->b != NULL && sub == 0;   /* 整块拷贝：sub 恒 0（聚合体 ABI 批 C 改形） */
    case H_S_EVAL:                                    /* 弃值：sub=0、无步长；++/--：sub=1 前置 / 2 后置，u.slot=±1 */
        if(n->a == NULL) return 0;
        if(sub == 0) return n->u.slot == -1;
        return (sub == 1 || sub == 2) && (n->u.slot == 1 || n->u.slot == -1);
    default: return 1;
    }
}

/* 带符号 64 位十进制 → HirWord（符号单列、lo 为绝对值）。-(v+1)+1 的写法避开 LLONG_MIN 取负溢出；
 * 超出 64 位由 hirl_num 拒绝（T0b 数值小）。 */
static void hirl_word(long long v, HirWord *w){
    memset(w, 0, sizeof *w);
    if(v < 0){
        w->neg = 1;
        w->lo = (unsigned long long)(-(v + 1)) + 1;
    } else w->lo = (unsigned long long)v;
}

static int hirl_edges_add(HirlRec *rec, int id, const int *to, int n);   /* 定义在 hirl_unreached 前 */

/* MEMBER：a 是指向完整 struct/union 的指针；u.slot 处得有一个字段，其类型与 ty（指向成员的指针）
 * 的基类型相容。C 前端只从字段表里查偏移，查不到就不建节点——文本里的越界/错配同理拒收。 */
static int hirl_member_ok(HirNode *base, Type *nty, long long off){
    Type *pt, *mt;
    TypeStruct *sd;
    int i;
    if(!base || !base->ty || type_kind(base->ty) != TY_PTR) return 0;
    if(!nty || type_kind(nty) != TY_PTR) return 0;
    pt = type_base(base->ty);
    mt = type_base(nty);
    if(!pt || (type_kind(pt) != TY_STRUCT && type_kind(pt) != TY_UNION)) return 0;
    sd = type_struct_info(pt);
    if(!sd || !sd->complete) return 0;
    for(i = 0; i < sd->nfields; i++)
        if(sd->fields[i].offset == (unsigned)off && type_compatible(sd->fields[i].type, mt)) return 1;
    return 0;
}

static int hirl_node_line(HirlRec *rec, char *tok[], int n){
    long long id = 0, sl = -1, lo = 0, ai = -1, bi = -1, ci = -1, na = -1;
    int op, sub = 0, k, nt = 0;
    int to[67], avids[64];
    Type *ty0 = NULL;
    HirNode *hx = NULL, *ka = NULL, *kb = NULL, *kc = NULL;
    char *name = NULL;
    if(!rec || n < 10) return 0;
    if(!hirl_num(tok[1], &id) || !hirl_num(tok[5], &sl) || !hirl_num(tok[6], &lo)
       || !hirl_num(tok[7], &ai) || !hirl_num(tok[8], &bi) || !hirl_num(tok[9], &ci)) return 0;
    if(id != rec->nnode) return 0;
    op = hirl_opcode(tok[2]);
    if(op < 0) return 0;
    if(!hirl_node_sub(op, tok[3], &sub)) return 0;
    if(!hirl_tytok(tok[4], &ty0)) return 0;
    if(ai < -1 || ai >= id || bi < -1 || bi >= id || ci < -1 || ci >= id) return 0;
    if(ai >= 0) ka = rec->nodes[ai];
    if(bi >= 0) kb = rec->nodes[bi];
    if(ci >= 0) kc = rec->nodes[ci];
    if(n >= 11 && strcmp(tok[10], "-")) name = tok[10];
    if(n >= 12 && !hirl_num(tok[11], &na)) return 0;
    if(op == H_CONST){
        HirWord w;
        hirl_word(lo, &w);
        hx = hir_const(rec->hc, ty0, w);
        if(hx) hx->sub = sub;
    } else if(op == H_SYM){
        HirWord w;
        if(!name) return 0;
        hirl_word(lo, &w);
        hx = hir_sym(rec->hc, strdup(name), w);
        if(hx) hx->ty = ty0;
    } else if(op == H_FRAME || op == H_LOCAL){
        if(sl < 0 || sl >= rec->hfn.nslots) return 0;
        hx = hir_stmt(rec->hc, op, NULL, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->u.slot = (int)sl; }
    } else if(op == H_MEMBER){
        if(sl < 0 || !hirl_member_ok(ka, ty0, sl)) return 0;
        hx = hir_stmt(rec->hc, op, ka, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->u.slot = (int)sl; }
    } else if(op == H_BIN){
        if(!ka || (!kb && sub != -2)) return 0;
        if(sub == -1 && !kc) return 0;
        if(hirl_cbin_sub(sub) && sl < 0) return 0;   /* test66 小批 + W2.2-S9：__cmpd 槽（0=var 左值） */
        hx = hir_bin(rec->hc, sub, ka, kb);
        if(hx){ hx->ty = ty0; if(sub == -1) hx->c = kc;
                if(hirl_cbin_sub(sub)) hx->u.slot = (int)sl;
}
    } else if(op == H_UN){
        if(!ka) return 0;
        hx = hir_un(rec->hc, sub, ka);
        if(hx) hx->ty = ty0;
    } else if(op == H_ICMP){
        if(!ka || !kb) return 0;
        hx = hir_cmp(rec->hc, 0, sub, ka, kb);
        if(hx) hx->ty = ty0;
    } else if(op == H_CONV){
        if(!ka || !ty0) return 0;
        hx = hir_conv(rec->hc, sub, ty0, ka);
    } else if(op == H_LOAD){
        if(!ka) return 0;
        hx = hir_load(rec->hc, ty0, 0, ka);
    } else if(op == H_INDEX){
        if(!ka || !kb) return 0;
        hx = hir_stmt(rec->hc, H_INDEX, ka, kb, NULL);
        if(hx) hx->ty = ty0;
    } else if(op == H_CALL){
        HirNode *args[64];
        if(n < 12 || na < 0 || na > 64) return 0;
        if(n < 12 + (int)na) return 0;
        if(!ka) return 0;
        for(k = 0; k < (int)na; k++){
            long long avid = -1;
            if(!hirl_num(tok[12 + k], &avid) || avid < 0 || avid >= id) return 0;
            args[k] = rec->nodes[avid];
            avids[k] = (int)avid;
        }
        /* 聚合体 ABI 批 C 改形：sret 缓冲由消费端统一暂存（hirl_sret_walk），不再从
           NODE b 字段读——字节恒等目标（C 文本路径）对聚合返回调用是两步（专用暂存
           缓冲 + copy_words），直写偏离该序。 */
        hx = hir_call(rec->hc, NULL, ka, NULL, args, (int)na);
        if(hx){ hx->ty = ty0; hx->sub = sub; }
    } else if(op == H_INCDEC){
        /* RFC-M4-03：值位置 ++/--（sub=1 前置/2 后置、val=±1 步长、a=左值地址） */
        if(!ka) return 0;
        hx = hir_stmt(rec->hc, op, ka, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->sub = sub; hx->u.slot = (int)sl; }
    } else if(op == H_S_EVAL){
        if(!ka) return 0;
        hx = hir_stmt(rec->hc, op, ka, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->sub = sub; hx->u.slot = (int)sl; }
    } else if(op == H_S_STORE){
        if(!ka || !kb) return 0;
        hx = hir_stmt(rec->hc, op, ka, kb, kc);
        if(hx){ hx->ty = ty0; hx->sub = sub; }
    } else {
        hx = hir_stmt(rec->hc, op, ka, kb, kc);
        if(hx){ hx->ty = ty0; hx->sub = sub; }
    }
    if(!hx) return 0;
    if(!hirl_shape_ok(hx)) return 0;                 /* 子节点有无、私有编码的取值域 */
    if(ai >= 0) to[nt++] = (int)ai;
    if(bi >= 0) to[nt++] = (int)bi;
    if(ci >= 0) to[nt++] = (int)ci;
    if(op == H_CALL) for(k = 0; k < na; k++) to[nt++] = avids[k];
    if(!hirl_edges_add(rec, (int)id, to, nt)) return 0;
    if(rec->nnode >= rec->capnode){
        int nc = rec->capnode ? rec->capnode * 2 : 64;
        HirNode **nv = realloc(rec->nodes, sizeof(HirNode*) * (size_t)nc);
        if(!nv) return 0;
        rec->nodes = nv;
        rec->capnode = nc;
    }
    rec->nodes[rec->nnode++] = hx;
    return 1;
}

static int hirl_root_line(HirlRec *rec, char *tok[], int n){
    long long rid = -1;
    if(!rec || n != 2 || !hirl_num(tok[1], &rid)) return 0;
    if(rid < 0 || rid >= rec->nnode) return 0;
    if(rec->got_root) return 0;
    if(rec->nodes[rid]->op < H_STMT_BASE) return 0;
    rec->hfn.body = rec->nodes[rid];
    rec->got_root = 1;
    return 1;
}

/* NODE 表里的节点必须全部从 ROOT 可达（CALL 连实参一起走）。不可达节点是生产者多建的——
 * 不影响产物，却会混进 HIRCONS 计数、掩盖两轨 HIR 不同形，所以一概拒收。
 * 子节点号在装载时记进邻接表（edge_from/child），这里只按下标走；显式栈，SEQ 链可以很长；
 * 不用 qsort/bsearch——guest libc 没有它们（自举链接会断）。 */
static int hirl_edges_add(HirlRec *rec, int id, const int *to, int n){
    int k, nc;
    int *nf;
    if(id + 1 >= rec->capfrom){
        nc = rec->capfrom ? rec->capfrom * 2 : 64;
        while(nc <= id + 1) nc *= 2;
        nf = realloc(rec->edge_from, sizeof(int) * (size_t)nc);
        if(!nf) return 0;
        rec->edge_from = nf;
        rec->capfrom = nc;
    }
    if(rec->nchild + n > rec->capchild){
        nc = rec->capchild ? rec->capchild * 2 : 256;
        while(nc < rec->nchild + n) nc *= 2;
        nf = realloc(rec->child, sizeof(int) * (size_t)nc);
        if(!nf) return 0;
        rec->child = nf;
        rec->capchild = nc;
    }
    rec->edge_from[id] = rec->nchild;
    for(k = 0; k < n; k++) rec->child[rec->nchild + k] = to[k];
    rec->nchild += n;
    return 1;
}

/* 返回 0 = 全可达；>0 = 第一个不可达节点的序号 + 1；-1 = 表不全或内存不足。 */
static int hirl_unreached(HirlRec *rec){
    char *mark = NULL;
    int *stk = NULL;
    int sp = 0, i, k, n = rec->nnode, first = -1;
    if(n <= 0 || !rec->edge_from || (!rec->child && rec->nchild > 0)) return -1;   /* 全无子节点的函数：child 表未分配，正常 */
    mark = calloc((size_t)n, 1);
    stk = malloc(sizeof(int) * (size_t)n);
    if(mark && stk){
        int root = -1;                            /* ROOT 节点下标；找不到 = 表不全，按 -1 处理 */
        rec->edge_from[n] = rec->nchild;          /* 末尾哨兵 */
        for(i = 0; i < n; i++)
            if(rec->nodes[i] == rec->hfn.body){ root = i; break; }
        if(root >= 0){                            /* ADR-57 R-2：清理汇合不用 goto 目标标签，嵌套等价改写 */
            mark[root] = 1;
            stk[sp++] = root;
            while(sp > 0){
                i = stk[--sp];
                for(k = rec->edge_from[i]; k < rec->edge_from[i + 1]; k++){
                    int c = rec->child[k];
                    if(mark[c]) continue;
                    mark[c] = 1;
                    stk[sp++] = c;
                }
            }
            first = 0;
            for(i = 0; i < n; i++)
                if(!mark[i]){ first = i + 1; break; }
        }
    }
    free(mark);
    free(stk);
    return first;
}

static int hirl_endfunc(HirlRec *rec, int hr_ix){
    HirDiag dg;
    int i, fi, bad, isvoid;
    if(!rec || !rec->got_root || !rec->hfn.body) return 0;
    fi = hirl_unreached(rec);
    if(fi != 0){
        fprintf(stderr, "trirv_cc: --hir %s 的 NODE 表有从 ROOT 不可达的节点（%d 号）\n", rec->name, fi - 1);
        return 0;
    }
    /* RETURN 与 FUNC 的返回类型须自洽：void 函数的 return 不带回值，非 void 函数的 return 必须带值 */
    isvoid = rec->ret_adt && type_kind(rec->ret_adt) == TY_VOID;
    for(i = 0; i < rec->nnode; i++)
        if(rec->nodes[i]->op == H_S_RETURN && isvoid != (rec->nodes[i]->a == NULL)){
            fprintf(stderr, "trirv_cc: --hir %s 的 RETURN 与返回类型不自洽（%d 号）\n", rec->name, i);
            return 0;
        }
    for(i = 0; i < rec->nparams; i++){
        if(!rec->pnames[i]) return 0;
        if(!rec->ptys[i]) return 0;
    }
    hir_diag_init(&dg, hirl_verify_sink, NULL);
    bad = hir_verify(&rec->hfn, &dg);
    if(bad != 0){
        fprintf(stderr, "trirv_cc: --hir hir_verify 拒绝 %s（%d 条违规）\n", rec->name, bad);
        return 0;
    }
    for(i = 0; i < SYM.NFN; i++)
        if(!strcmp(symfn_name(i), rec->name)) return 0;
    /* RFC-M4-04：直接登记 HIR 条目，不造 N_FUNC/N_BLOCK/fx 假 AST。 */
    fi = symfn_add_hir(rec, hr_ix);
    GROW(SYM.DEFER_FNS, SYM.CAPDEFER, SYM.NDEFER, int);
    SYM.DEFER_FNS[SYM.NDEFER++] = fi;
    HIR_TOTAL_NODES += rec->nnode;
    return 1;
}

/* 读 HIR 1 模块文本 → 类型/全局/字符串/函数表 → 逐函数校验并挂进 FNS/DEFER_FNS。
 * 返回 0 = 成功；非 0 = 失败（调用方在 main 里直接 return 1，不写产物）。 */
static int hirl_boot(const char *path){
    FILE *fp;
    char line[4096];
    char *tok[256];
    int n, got_hdr = 0, got_end = 0;
    HirlRec *cur = NULL;
    int cur_ix = -1;
    fp = fopen(path, "r");
    if(!fp){ fprintf(stderr, "trirv_cc: --hir 打不开 '%s'\n", path); return 1; }
    while(fgets(line, sizeof line, fp)){
        n = hirl_split(line, tok, 256);
        if(n == 0) continue;
        if(!got_hdr){
            if(n != 2 || strcmp(tok[0], "HIR") || strcmp(tok[1], "1")){
                fprintf(stderr, "trirv_cc: --hir 首行须为 'HIR 1'\n");
                fclose(fp); return 1;
            }
            got_hdr = 1;
            continue;
        }
        if(got_end){
            fprintf(stderr, "trirv_cc: --hir END 之后有多余内容\n");
            fclose(fp); return 1;
        }
        if(!strcmp(tok[0], "STRUCT")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir STRUCT 不得在 FUNC 内\n"); fclose(fp); return 1; }
            if(!hirl_struct_line(tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 STRUCT 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "STR")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir STR 不得在 FUNC 内\n"); fclose(fp); return 1; }
            if(!hirl_str_line(tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 STR 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "GLOB")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir GLOB 不得在 FUNC 内\n"); fclose(fp); return 1; }
            if(!hirl_glob_line(tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 GLOB 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "FUNC")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir FUNC 未以 ENDFUNC 收尾\n"); fclose(fp); return 1; }
            GROW(HIR_RECS, HIR_CAPREC, HIR_NREC, HirlRec);
            memset(&HIR_RECS[HIR_NREC], 0, sizeof(HirlRec));
            if(!hirl_func_line(&HIR_RECS[HIR_NREC], tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 FUNC 行\n");
                fclose(fp); return 1;
            }
            cur = &HIR_RECS[HIR_NREC];
            cur_ix = HIR_NREC;
            HIR_NREC++;
        } else if(!strcmp(tok[0], "PARAM")){
            if(!hirl_param_line(cur, tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 PARAM 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "SLOT")){
            if(!hirl_slot_line(cur, tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 SLOT 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "NODE")){
            if(!hirl_node_line(cur, tok, n)){
                /* 诊断号只走装载器自己的 hirl_num——atoll 不在自举链接单元里，
                 * 引用进符号表后 guest 链接必断（L3 实证）。 */
                long long _dn;
                int _di;
                fprintf(stderr, "trirv_cc: --hir 坏的 NODE 行（第 %d 号）:",
                    hirl_num(tok[1], &_dn) ? (int)_dn : -1);
                for(_di = 0; _di < n; _di++) fprintf(stderr, " %s", tok[_di]);
                fprintf(stderr, "\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "ROOT")){
            if(!hirl_root_line(cur, tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 ROOT 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "ENDFUNC")){
            if(!cur){
                fprintf(stderr, "trirv_cc: --hir 多余的 ENDFUNC\n");
                fclose(fp); return 1;
            }
            if(!hirl_endfunc(&HIR_RECS[cur_ix], cur_ix)){
                fclose(fp); return 1;
            }
            cur = NULL;
            cur_ix = -1;
        } else if(!strcmp(tok[0], "END")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir END 前缺 ENDFUNC\n"); fclose(fp); return 1; }
            got_end = 1;
        } else {
            fprintf(stderr, "trirv_cc: --hir 未知行 '%s'\n", tok[0]);
            fclose(fp); return 1;
        }
    }
    fclose(fp);
    if(!got_hdr || cur || HIR_NREC == 0){
        fprintf(stderr, "trirv_cc: --hir 内容不完整（hdr=%d cur=%d fns=%d）\n", got_hdr, cur != NULL, HIR_NREC);
        return 1;
    }
    fprintf(stderr, "HIRCONS fns=%d nodes=%d\n", HIR_NREC, HIR_TOTAL_NODES);
    HIR_INPUT_MODE = 1;
    return 0;
}

/* --hir 入口：收集 -l、拒 .trvo 产出、装载模块。返回非 0 = 失败（main 原样返回，不写产物）。
 * 待导入库表是 main 的函数内 static，经出参写入。 */
static int hirl_main(int argc, char **argv, char ***paths, int *npaths, int *cappaths){
    for(int ai=2;ai<argc;ai++){
        if(!strcmp(argv[ai],"-l")){
            if(ai+1>=argc){ fprintf(stderr,"-l needs file\n"); return 1; }
            ai++;
            { size_t L=strlen(argv[ai]);
              if(L>5&&!strcmp(argv[ai]+L-5,".trvo")){
                  *paths=grow(*paths,cappaths,*npaths,sizeof(char*));
                  (*paths)[(*npaths)++]=strdup(argv[ai]);
              } else {
                  fprintf(stderr,"--hir: -l 仅支持 .trvo 库文件（got '%s'）\n",argv[ai]);
                  return 1;
              } }
        } else if(!strcmp(argv[ai],"-I")){ ai++;
        } else if(argv[ai][0]=='-'&&argv[ai][1]=='I'){ continue; }
    }
    if(strlen(argv[2])>5 && !strcmp(argv[2]+strlen(argv[2])-5,".trvo")){
        fprintf(stderr,"trirv_cc: --hir 只产出 .trv 可执行文件（.trvo 导出要写类型串，直出路径不建类型串通道）\n");
        return 1;
    }
    if(hirl_boot(argv[1])) return 1;
    CG.IS_TRVO = 0;
    return 0;
}

/* 模块 STR 表 → STRSEG/STRBASE（在 assign_glob_addrs 之后、字符串段起点已定之后调用）。 */
static void hirl_strings_layout(void){
    int i, k;
    HIR_STR_BASE = CG.NSTR;
    for(i = 0; i < HIR_NSTR; i++){
        int len = HIR_STRS[i].len;
        char *buf = malloc((size_t)len + 1);
        const char *h = HIR_STRS[i].hex;
        if(!buf){ fprintf(stderr, "trirv_cc: out of memory（HIR 字符串）\n"); exit(125); }
        for(k = 0; k < len; k++){
            int hi = hirl_hexval((unsigned char)h[2 * k]);
            int lo = hirl_hexval((unsigned char)h[2 * k + 1]);
            buf[k] = (char)(hi * 16 + lo);
        }
        buf[len] = 0;
        GROW(CG.STRSEG, CG.CAPSTR, CG.NSTR, char*);
        GROW(CG.STRLEN, CG.CAPSTRLEN, CG.NSTR, int);
        CG.STRSEG[CG.NSTR] = buf;
        CG.STRLEN[CG.NSTR] = len;
        CG.NSTR++;
        CG.STRBASE += len;
    }
}

/* ---- gen_func_hir 辅助：从 HIR 树求调用/常量/帧槽面 ---- */
static int hirl_has_any_call(HirNode *n){
    if(!n) return 0;
    if(n->op == H_CALL) return 1;
    if(hirl_has_any_call(n->a) || hirl_has_any_call(n->b) || hirl_has_any_call(n->c)) return 1;
    return 0;
}

static int hirl_has_call(HirNode *n){
    int i;
    if(!n) return 0;
    if(n->op == H_CALL){
        int sys = 0;
        if(n->sub != 1 && n->a && n->a->op == H_SYM && n->a->u.symref
           && is_syscall_name(n->a->u.symref->name)) sys = 1;
        if(!sys) return 1;
        if(hirl_has_call(n->a)) return 1;
        if(n->u.call) for(i = 0; i < n->u.call->nargs; i++)
            if(hirl_has_call(n->u.call->args[i])) return 1;
        return 0;
    }
    if(hirl_has_call(n->a) || hirl_has_call(n->b) || hirl_has_call(n->c)) return 1;
    return 0;
}

static int hirl_max_args(HirNode *n){
    int m = 0, v, i;
    if(!n) return 0;
    if(n->op == H_CALL && n->u.call && n->u.call->nargs > m) m = n->u.call->nargs;
    v = hirl_max_args(n->a); if(v > m) m = v;
    v = hirl_max_args(n->b); if(v > m) m = v;
    v = hirl_max_args(n->c); if(v > m) m = v;
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++){
            v = hirl_max_args(n->u.call->args[i]);
            if(v > m) m = v;
        }
    return m;
}

static void hirl_argblk_walk(HirNode *n, int depth, int *maxd){
    int i;
    if(!n) return;
    if(n->op == H_CALL){
        if(depth > *maxd) *maxd = depth;
        depth++;
    }
    hirl_argblk_walk(n->a, depth, maxd);
    hirl_argblk_walk(n->b, depth, maxd);
    hirl_argblk_walk(n->c, depth, maxd);
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++)
            hirl_argblk_walk(n->u.call->args[i], depth, maxd);
}

static int hirl_is_rec(Type *adt);

/* 聚合体 ABI 批 A：HIR 树的 sret 调用点缓冲编号（镜像 sret_slot_walk:10118）——
 * 每个「返回聚合体的 H_CALL」在 CG.LOC 追加合成 spilled 槽（is_static=1：跳过
 * spillbase 调整与寄存器分配），c->sret_buf 指向该槽的 H_FRAME 节点（地址语义，
 * hir.h 契约原文），sret_bytes 累计。合成槽的 off 在 CG.SRET_BASE 赋值后统一置
 * SRET_BASE+k*size（gen_func_hir 收尾）。返回 -1 = 内存不足。 */
static int hirl_sret_walk(HirNode *n, HirCtx *hc, int *cur, int *cnt){
    int i;
    if(!n) return 0;
    if(n->op == H_CALL && n->u.call){
        HirCall *c = n->u.call;
        /* 装载路径的 c->fty 为空（HIR 文本只有返回类型）——节点 ty 即返回类型
           （hir_call 对 fty 也取 type_ret 作 n->ty，两路径同源）。 */
        Type *rt = c->fty ? type_ret(c->fty) : n->ty;
        if(rt && hirl_is_rec(rt)){
            /* 聚合体 ABI 批 C 改形：无条件暂存（镜像 legacy sret_slot_walk:10118——
               缓冲是调用方帧内的消费端产物，不由生产者指定） */
            LocVar *v = loc_new();
            HirNode *b;
            if(!v) return -1;
            v->name = "__sretbuf";
            v->ty = "int*";
            v->adt = rt;                          /* 缓冲尺寸 = 结构体本身（收尾循环用） */
            v->spilled = 1;
            v->is_static = 1;                     /* 跳过 spillbase 调整与寄存器分配（hir_sret_buf_walk 同） */
            v->scope = CG.CUR_SCOPE;
            b = hir_new(hc, H_FRAME);
            if(!b) return -1;
            b->u.slot = (int)(v - CG.LOC);
            b->ty = type_ptr(CX.types, rt, 0);
            c->sret_buf = b;
            (*cnt)++;
            *cur += (int)type_size(rt);
        }
        for(i = 0; i < c->nargs; i++)
            if(hirl_sret_walk(c->args[i], hc, cur, cnt)) return -1;
    }
    if(hirl_sret_walk(n->a, hc, cur, cnt)) return -1;
    if(hirl_sret_walk(n->b, hc, cur, cnt)) return -1;
    if(hirl_sret_walk(n->c, hc, cur, cnt)) return -1;
    return 0;
}

/* 聚合体 ABI 批 A：__sretptr 插在形参与局部之间后，局部槽的 CG.LOC 下标 = 槽号+1；
 * H_LOCAL/H_FRAME 的 u.slot（生产者槽号）同步重映射。只动这两类节点——H_S_EVAL 的
 * u.slot 是 ±1 步长，不是槽号。返回 -1 = 内存不足（本遍不分配，恒 0；签名对称）。 */
static int hirl_remap_slots(HirNode *n, int nparams){
    int i;
    if(!n) return 0;
    if((n->op == H_LOCAL || n->op == H_FRAME) && n->u.slot >= nparams) n->u.slot++;
    if(n->op == H_CALL && n->u.call){
        for(i = 0; i < n->u.call->nargs; i++)
            if(hirl_remap_slots(n->u.call->args[i], nparams)) return -1;
    }
    if(hirl_remap_slots(n->a, nparams)) return -1;
    if(hirl_remap_slots(n->b, nparams)) return -1;
    if(hirl_remap_slots(n->c, nparams)) return -1;
    return 0;
}

static void hirl_collect_consts(HirNode *n){
    int i;
    if(!n || CG.CC_N >= CC_MAX) return;
    if(n->op == H_CONST){
        if(n->sub == -1) return;
        {
            tri_wide v = hr_wide_of(n->u.w);
            tri_wide av = v < 0 ? -v : v;
            if(av > 1093){
                for(i = 0; i < CG.CC_N; i++) if(CG.CC_V[i] == v) return;
                CG.CC_V[CG.CC_N++] = v;
            }
        }
        return;
    }
    hirl_collect_consts(n->a);
    hirl_collect_consts(n->b);
    hirl_collect_consts(n->c);
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++) hirl_collect_consts(n->u.call->args[i]);
}

static void hirl_mark_frames(HirNode *n, int *flag, int nslots){
    int i;
    if(!n) return;
    if(n->op == H_FRAME && n->u.slot >= 0 && n->u.slot < nslots) flag[n->u.slot] = 1;
    /* test66 小批：值位置复合赋值（CADD/CSUB）的 __cmpd 槽（u.slot 1 基）必须落栈——
     * cv3 发射器以 h->off 走帧偏移，寄存器常驻会把地址暂存写进帧首（镜像 M3
     * collect_decls 对这些槽的直接 h->spilled=1）。 */
    if(n->op == H_BIN && hirl_cbin_sub(n->sub)
       && n->u.slot >= 1 && n->u.slot <= nslots) flag[n->u.slot - 1] = 1;
    hirl_mark_frames(n->a, flag, nslots);
    hirl_mark_frames(n->b, flag, nslots);
    hirl_mark_frames(n->c, flag, nslots);
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++)
            hirl_mark_frames(n->u.call->args[i], flag, nslots);
}

/* HIR 语句链是否以 H_S_RETURN 收尾（镜像 ends_with_return 的 AST 判定）。 */
static int hirl_ends_return(HirNode *n){
    if(!n) return 0;
    if(n->op == H_S_RETURN) return 1;
    if(n->op == H_S_SEQ && n->b) return hirl_ends_return(n->b);
    return 0;
}

static int hirl_slot_type_spilled(Type *adt){
    int k;
    if(!adt) return 0;
    k = type_kind(adt);
    if(k == TY_ARRAY) return 1;
    if(is_char_t(adt)) return 1;
    if(k == TY_BOOL) return 1;
    if(k == TY_BITINT) return 1;
    if(k == TY_STRUCT || k == TY_UNION) return 1;
    if(k == TY_TINT2 || k == TY_TBOOL) return 1;
    if(is_va_list_t(adt)) return 1;
    if(type_is_volatile(adt)) return 1;
    return 0;
}

static int hirl_is_rec(Type *adt){
    int k = adt ? type_kind(adt) : TY_VOID;
    return k == TY_STRUCT || k == TY_UNION;
}

/* 通用 gen_func_hir：逐条镜像 gen_func 的帧布局/寄存器/形参装载/序言尾声，函数体走既有的
 * hr_emit_expr（与 C 文本路径的 gen_stmt 由 hir_dual 证明指令序相同）。 */
static void gen_func_hir(HirlRec *rec){
    HirFunction *hf;
    Type *oren;
    int i, k, pscope, spill = 0, ns = 0, fspill = 0, r;
    int anycall, hascall, arg_maxd = 0, narg_slots, argsz, sret_bytes = 0;
    int call_bytes, framesize, need_frame, abase, savbase, spillbase;
    int sregs[16];
    int nslots;
    int *addr_flag = NULL;
    if(!rec){ fprintf(stderr, "trirv_cc: internal: gen_func_hir 收到空记录\n"); exit(1); }
    hf = &rec->hfn;
    memset(CG.USEDREG, 0, sizeof(CG.USEDREG));
    CG.NLOC = 0; CG.CMPD_USED = 0; CG.NLOOP = 0;
    CG.CURFN = rec->name; CG.NFIXED = rec->nparams;
    CG.HIR_CALL_DEPTH = 0; CG.NVMTV = 0;
    for(i = 0; i < 256; i++) CG.VLA_MARK[i] = -1;
    CG.NBLK = 0; CG.NGOTOL = CG.NGOTOG = 0;
    CG.NSCOPE = 0; scope_new(-1); pscope = scope_new(0); CG.CUR_SCOPE = pscope;
    CG.FUNC_EPILOGUE = newlbl("epi");
    anycall = hirl_has_any_call(hf->body);
    hascall = hirl_has_call(hf->body);
    oren = rec->ret_adt;
    /* 聚合体 ABI 批 A：FUNC_SRET 从 AST 推导（gen_func:15221 同形）；装载路径（批 C）
     * 的合成节点 fx 为空时暂按 0。 */
    CG.FUNC_SRET = (oren && hirl_is_rec(oren)) ? 1 : 0;
    CG.FUNC_RET_BYTES = CG.FUNC_SRET ? (int)type_size(oren) : 0;
    CG.FUNC_RET_ADT = oren;
    CG.FUNC_RET_BITW = 0; CG.FUNC_RET_BITS = 0;
    if(oren && type_kind(oren) == TY_BITINT){
        CG.FUNC_RET_BITW = oren->bit_width;
        CG.FUNC_RET_BITS = oren->bit_signed;
    }
    CG.FUNC_RET_BOOL = oren && type_kind(oren) == TY_BOOL;
    abase = CG.FUNC_SRET ? 1 : 0;                       /* sret 占 a0（gen_func:15228 同形） */
    pp_set(!anycall && !rec->variadic, rec->nparams);
    nslots = hf->nslots;
    addr_flag = calloc((size_t)(nslots ? nslots : 1), sizeof(int));
    if(!addr_flag){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    hirl_mark_frames(hf->body, addr_flag, nslots);
    for(i = 0; i < nslots; i++){
        HirSlot *sl = &hf->slots[i];
        LocVar *v = loc_new();
        v->name = rec->slot_names[i];
        v->ty = NULL;                            /* 类型串留空：HIR 发射只读 adt */
        v->adt = sl->ty;
        v->scope = pscope;
        v->spilled = 0;
        if(hirl_slot_type_spilled(sl->ty)) v->spilled = 1;
        if(addr_flag[i]) v->spilled = 1;
        if(sl->kind == H_SLOT_PARAM){
            int isarr = v->adt && type_kind(v->adt) == TY_ARRAY;
            int isrec = v->adt && (type_kind(v->adt) == TY_STRUCT || type_kind(v->adt) == TY_UNION);
            if(!anycall && !isarr && !is_char_t(v->adt)
               && !(v->adt && type_kind(v->adt) == TY_BOOL) && !isrec
               && !type_is_volatile(v->adt) && i < 8 - abase){
                v->reg = 10 + abase + i;
                reg_take(v->reg);
            }
        }
    }
    CG.CUR_SCOPE = pscope;
    free(addr_flag);
    /* 聚合体 ABI 批 A：sret 函数的 __sretptr 槽——必须排在形参之后、局部之前
       （gen_func:15375 同律「必须排在形参之后：下面按 LOC[i] 索引形参」：prologue
       参数循环按形参序号索引 CG.LOC[i]，插在最前会把 a1 写进 __sretptr 槽并吃掉
       首形参装载）。槽表序 = 形参→局部，插入后局部槽的 CG.LOC 下标 = 槽号+1，
       H_LOCAL/H_FRAME 的 u.slot 同步重映射（hirl_remap_slots）。 */
    CG.FUNC_SRET_LOC = -1;
    if(CG.FUNC_SRET){
        LocVar svb, *vb = loc_new();
        if(!vb){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
        vb->name = "__sretptr"; vb->ty = "int*";
        vb->adt = type_ptr(CX.types, slot_int_t(), 0);
        vb->spilled = 1; vb->scope = pscope;
        svb = *vb;                              /* 后移会覆写 vb 本体，先拷走 */
        for(i = CG.NLOC - 1; i > rec->nparams; i--) CG.LOC[i] = CG.LOC[i - 1];
        CG.LOC[rec->nparams] = svb;
        CG.FUNC_SRET_LOC = rec->nparams;
        if(hirl_remap_slots(hf->body, rec->nparams)){
            fprintf(stderr, "trirv_cc: out of memory\n"); exit(125);
        }
    }
    for(i = 0; i < CG.NLOC; i++)
        if(!CG.LOC[i].is_static && !CG.LOC[i].spilled
           && ((CG.LOC[i].adt && type_kind(CG.LOC[i].adt) == TY_TINT2)
               || (CG.LOC[i].adt && type_kind(CG.LOC[i].adt) == TY_TBOOL)
               || (CG.LOC[i].adt && type_kind(CG.LOC[i].adt) == TY_BITINT)))
            CG.LOC[i].spilled = 1;
    for(i = 0; i < CG.NLOC; i++){
        if(CG.LOC[i].is_static) continue;
        if(CG.LOC[i].spilled){
            if(CG.LOC[i].reg > 0){ CG.USEDREG[CG.LOC[i].reg] = 0; CG.LOC[i].reg = 0; }
            continue;
        }
        if(CG.LOC[i].reg > 0) continue;
        r = reg_alloc_persistent();
        if(r < 0) CG.LOC[i].spilled = 1;
        else CG.LOC[i].reg = r;
    }
    for(i = 0; i < CG.NLOC; i++)
        if(!CG.LOC[i].is_static && CG.LOC[i].spilled){
            if(!CG.LOC[i].adt){
                fprintf(stderr, "trirv_cc: internal: spilled local '%s' has no semantic type\n", CG.LOC[i].name);
                exit(1);
            }
            CG.LOC[i].off = spill;
            spill += (int)type_size(CG.LOC[i].adt);
        }
    if(getenv("TRV_DUMP_LOC")) for(i=0;i<CG.NLOC;i++)
        fprintf(stderr,"[hir-loc] %-12s ty=%-16s sp=%d off=%d reg=%d static=%d\n",CG.LOC[i].name,CG.LOC[i].ty,CG.LOC[i].spilled,CG.LOC[i].off,CG.LOC[i].reg,CG.LOC[i].is_static);
    CG.CC_N = 0;
    hirl_collect_consts(hf->body);
    if(!CG.PP_SAVED && CG.CC_N > 0){
        static int scout[6] = {9, 22, 23, 24, 25, 26};
        int got = 0;
        for(i = 0; i < 6 && got < CG.CC_N; i++)
            if(!CG.USEDREG[scout[i]]){ CG.USEDREG[scout[i]] = 1; CG.CC_R[got++] = scout[i]; }
        CG.CC_N = got;
    } else CG.CC_N = 0;
    ns = 0;
    if(CG.PP_SAVED){
        for(k = 0; k < CG.reg_pool_n; k++)
            if(CG.USEDREG[CG.PP_POOL[k]]) sregs[ns++] = CG.PP_POOL[k];
    } else {
        for(k = 0; k < CG.CC_N; k++) sregs[ns++] = CG.CC_R[k];
    }
    need_frame = hascall || spill > 0 || ns > 0 || fspill > 0;
    savbase = 0;
    spillbase = ns * 9;
    CG.FSPILL_OFF = fspill ? spillbase + spill : -1;
    CG.CSAVE_OFF = spillbase + spill + fspill;
    CG.ARG_OFF = CG.CSAVE_OFF + TPOOL_CAP * 9;
    narg_slots = 8;
    { int ma = hirl_max_args(hf->body); if(ma > narg_slots) narg_slots = ma + 2; }
    hirl_argblk_walk(hf->body, 0, &arg_maxd);
    /* 聚合体 ABI 批 A：sret 调用点缓冲编号（在 CG.LOC 已含参数/局部后、帧布局前）；
       *cur 的起点 = 0，sret_bytes 由 cnt 个槽各 ret 尺寸累计——合成槽的 off 在
       CG.SRET_BASE 赋值后统一置（见下方收尾循环）。 */
    { int sc = 0;
      if(hirl_sret_walk(hf->body, rec->hc, &sret_bytes, &sc)){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    }
    argsz = narg_slots * 9;
    CG.ARG_SZ = argsz;
    CG.SRET_BASE = hascall ? (CG.ARG_OFF + (arg_maxd + 1) * argsz) : CG.CSAVE_OFF;
    /* 聚合体 ABI 批 A：合成 sret 槽的 off = SRET_BASE + k*size（不占 spill 区，遍历
       CG.LOC 里名字 __sretbuf 的合成槽，按 is_static 槽的顺序即 walk 顺序）。 */
    { int soff = 0;
      for(i = 0; i < CG.NLOC; i++)
          if(CG.LOC[i].is_static && CG.LOC[i].spilled && CG.LOC[i].adt
             && CG.LOC[i].name && !strcmp(CG.LOC[i].name, "__sretbuf")){
              CG.LOC[i].off = CG.SRET_BASE + soff;
              soff += (int)type_size(CG.LOC[i].adt);
          }
    }
    call_bytes = (hascall ? (TPOOL_CAP * 9 + (arg_maxd + 1) * argsz) : 0) + sret_bytes;
    framesize = 18 + ns * 9 + spill + fspill + call_bytes;
    CG.CUR_FRAME = need_frame ? framesize : -1;
    if(getenv("TRV_DUMP_CC"))
        fprintf(stderr, "[cc] %s: CC_N=%d ns=%d spill=%d hascall=%d need_frame=%d\n",
                rec->name, CG.CC_N, ns, spill, hascall, need_frame);
    if(need_frame){
        emit_ldst("SW", 8, 0, 2);
        if(hascall) emit_ldst("SW", 1, 9, 2);
        emit_ri("ADDI", FP, SP, 18);
        for(k = 0; k < ns; k++) emit_ldst("SW", sregs[k], savbase + k * 9, 8);
        if(framesize > 0){
            if(framesize <= 1093) emit_ri("ADDI", SP, SP, framesize);
            else { load_imm(SCRATCH, framesize); emit_rr("ADD", SP, SP, SCRATCH); }
        }
    }
    if(need_frame) for(i = 0; i < CG.NLOC; i++)
        if(CG.LOC[i].spilled && !CG.LOC[i].is_static) CG.LOC[i].off += spillbase;
    CG.TDN = 0;
    if(CG.FUNC_SRET) store_off(10, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t());   /* a0→__sretptr（15378 同形） */
    for(i = 8 - abase; i < rec->nparams; i++){
        LocVar *v = &CG.LOC[i];
        int rr = tacq();
        load_off(rr, 31, i * 9, slot_int_t());
        if(hirl_is_rec(v->adt)){
            int dst = tacq();
            addr_add_off(dst, 8, v->off);
            copy_words(dst, rr, (long long)type_size(v->adt));
        } else if(v->spilled) store_off(rr, 8, v->off, v->adt);
        else emit_ri("ADDI", v->reg, rr, 0);
        CG.TDN = 0;
    }
    for(i = 0; i < CG.CC_N; i++) load_imm128(CG.CC_R[i], (tri_wide)CG.CC_V[i]);
    CG.TDN = 0;
    for(i = 0; i < rec->nparams && i < 8 - abase; i++){
        LocVar *v = &CG.LOC[i];
        if(hirl_is_rec(v->adt)){
            int dst = tacq(), src = tacq();
            addr_add_off(dst, 8, v->off);
            emit_ri("ADDI", src, 10 + i + abase, 0);
            copy_words(dst, src, (long long)type_size(v->adt));
            CG.TDN = 0;
        } else if(v->spilled){
            if(is_char_t(v->adt) || (v->adt && type_kind(v->adt) == TY_BOOL)
               || (v->adt && type_kind(v->adt) == TY_TINT2)
               || (v->adt && type_kind(v->adt) == TY_TBOOL)
               || (v->adt && type_kind(v->adt) == TY_BITINT)){
                int rr = tacq();
                emit_ri("ADDI", rr, 10 + i + abase, 0);
                store_off(rr, 8, v->off, v->adt);
                CG.TDN = 0;
            } else {
                store_off(10 + i + abase, 8, v->off, v->adt);
            }
        } else if(v->reg != 10 + abase + i){
            emit_ri("ADDI", v->reg, 10 + i + abase, 0);
        }
    }
    CG.TDN = 0;
    CG.TN = 7;
    for(r = 10; r < 18; r++)
        if(!CG.USEDREG[r] && CG.TN < TPOOL_CAP) CG.TPOOL[CG.TN++] = r;
    CG.TY_ANNOT = 1;
    CG.TDN = 0;
    hr_emit_expr(hf->body);
    CG.TDN = 0;
    CG.TY_ANNOT = 0;
    if(!hirl_ends_return(hf->body)) emit_ri("ADDI", 10, ZERO, 0);
    lbl(CG.FUNC_EPILOGUE);
    if(need_frame){
        for(k = 0; k < ns; k++) emit_ldst("LW", sregs[k], savbase + k * 9, 8);
        if(hascall) emit_ldst("LW", 1, -9, 8);
        emit_ri("ADDI", SP, FP, -18);
        emit_ldst("LW", 8, 0, 2);
    }
    emit_jalr0(ZERO,RA);
    free(hf->slots);
    hf->slots = NULL;
    if(rec->hc){ hir_ctx_free(rec->hc); rec->hc = NULL; }
}

/* ===================== 汇编器：文本 -> 20-trit 机器码 ===================== */
typedef struct { char*name; int idx; } Label;
/* 0.1.20：标签名→LABS 下标开放寻址哈希。自举 stage2 的 assemble_all
 * 旧实现每次分支/&符号都线性扫 7 万标签 → O(n²)，guest 5e9 步仍未
 * 汇编完；哈希后每次 O(1)。 */
typedef struct { int **blk; int nblk; int cap; } LHash;
#define LH_SLOTS 243
#define LHP(h,i) ((h)->blk[(unsigned)(i)/LH_SLOTS]+(unsigned)(i)%LH_SLOTS)
/* ---- 模块状态 LINK（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 LINK.<成员>（不写 CX.xxx->）。 */
typedef struct LinkState {
    Label *LABS;
    int NLAB;
    LHash LBL_H;
    LHash PL_H;
    /* 0.1.16：上一轮计数标签（前向 &func 引用在当轮 LABS 尚未出现——
     * 旧实现按 7 槽保守上界，编码期实际 2 槽 → 后续标签整体偏移，
     * 跳转落到函数中间。计数期用上一轮位置即可收敛到编码布局。） */
    Label *PLABS;
    int NPLAB;
    /* 弱别名表（2026-11-22 A6 最小弱符号）：ALIAS a → b（#pragma weak a = b）。
     * 语义=名称映射：引用 a 在汇编期解析到 b 的地址；若合并符号空间另有 a 的
     * 强定义（如平台自带 strchr），add_label 先到先得于 a 本名 → 强定义自然
     * 覆盖别名（后者仅在无强定义时由引用按别名命中）。musl weak_alias 形态。
     * 全局符号/弱全局变量不支持（记账）。 */
    char **ALIAS_NAMES;
    char **ALIAS_REAL;
    int NALIAS;
    int CAPALIAS_N;
    int CAPALIAS_R;   /* 双容量独立（共享 cap 的 GROW 对会漏分配——实证） */
    /* ============ TRVO 中间格式导入 ============
     * -l xxx.trvo：读回先前导出的目标文件。函数汇编体进独立缓冲 TVO_OUT
     * （两遍 gen 会清 OUT，TVO_OUT 在 assemble_all 之前统一 append），
     * 函数登记 FNS（fbody=NULL 标记"体已在 TVO_OUT"，gen_func 跳过），
     * 标签计数续接（LBLBASE），全局/字符串地址由既有分配器统一排布。 */
    char **TVO_OUT;
    int NTVO;
    int CAPTVO;
    int TVO_SEQ;   /* 导入单元序号：标签改写 _L<n> -> _X<seq>_<n> */
    char *TVO_LINE;
    size_t CAPTVO_LINE;
    /* 导入单元的 static 函数改名 _XF<unit>_<name>：定义标签与单元内引用（直接调用、取址）
     * 同改，不进全局命名空间。此前 static 函数被当全局符号导出：不同单元的同名 static
     * 假重复链接错；主单元调用未定义的外部函数时被库里的同名 static 静默绑上
     * （2026-12-05 实测：nope() 链到了别单元的 static nope）。按标识符词边界匹配。 */
    char *TVO_ST;
    int NTVO_ST;
    int CAPTVO_ST;
    int TVO_UNIT;   /* 名字定长 64 字一档 */
    /* ============ 链接期未定义引用检测 ============
     * 拼接完成后（所有翻译单元的 FNS 已合表），逐函数扫调用点：
     * callee 既非 syscall、又无定义、又不是本函数形参（函数指针形参走
     * 间接调用路径）、也不是全局变量 —— 就是未定义引用。
     * 对齐 gcc 链接器的 undefined reference 报错。 */
    const char **UNDEF_PARAMS;
    int NUNDEF_PARAMS;
    /* TRV2 发射用：函数地址常量展开段记录（slot 起止 + 标签槽） */
    int *SYM_S;
    int *SYM_E;
    int *SYM_LBL;
    int NSYM;
    int CAPSYM;
    /* ARCH-TRAMPO：veneer LUI 槽位随流重写表（槽号 + 目标标签槽）。 */
    int *SYMRAW_S;
    int *SYMRAW_L;
    int NSYMRAW;
    int CAPSYMRAW;
    Node **REL_Q;
    int REL_N;
    int REL_CAP;   /* 待释放节点队列（见下） */
} LinkState;
static LinkState LINK;          /* 零初始化；非零默认值见 cx_init() */

/* ---- L15 W4.1 细块视图：标签表 LABS / PLABS（表 0 = 本轮，表 1 = 上一轮快照）------------------
 * 两张表原是 GROW 倍增的整块数组：汇编计数轮里倍增到 589,824 的 realloc 放不进降低点之后最大只剩
 * 246,510 的空闲洞（W4.1 RFC 实测），把 brk 顶高 884,772 + 589,842。改成固定块长 3^6 = 729 项
 * （13,122 tryte）逐块 malloc，每块落得进碎洞；每张表块数上限 3^5 = 243（177,147 项），超限硬报错。
 * 取项只经 lt_at(表号, i)；容量隐含，旧 CAPLAB / CAPPLAB 字段退役。 */
#define LT_SLOTS 729
#define LT_MAXC 243
static Label *LT_BLK[2][LT_MAXC];
static int LT_N[2];
static Label*lt_at(int t,int i){
    int c=(unsigned)(i)/LT_SLOTS;
    while(c>=LT_N[t]){
        if(c>=LT_MAXC){ fprintf(stderr,"[asm] 标签表块数超限（表 %d，块 %d）\n",t,c); exit(3); }
        LT_BLK[t][LT_N[t]]=malloc(sizeof(Label)*LT_SLOTS);
        if(!LT_BLK[t][LT_N[t]]){ fprintf(stderr,"trirv_cc: out of memory（标签表）\n"); exit(125); }
        LT_N[t]++;
    }
    return LT_BLK[t][c]+(unsigned)(i)%LT_SLOTS;
}

static unsigned lbl_hash(const char*s){
    unsigned h=5381;
    while(*s) h=h*33u+(unsigned char)*s++;
    return h;
}
static void lh_build(LHash*h,int t,int n){
    /* 2026-12-15 降堆：标签哈希负载因子从 ≤0.5 放宽到 ≤0.7。自编译 17,865 个标签 → 表从
     * 65,536 槽降到 32,768 槽（每槽 1 个 int＝9 tryte）：LBL_H + PL_H 两份合计省约 590k
     * tryte（48.66% → 约 47.5%）。开放寻址线性探测在 0.7 负载下探测长度仍可接受
     * （查表只在汇编期，且结果与表大小无关）。 */
    int cap=16; while((long long)cap*7 < (long long)n*10) cap*=2;
    if(cap!=h->cap){
        int c;
        for(c=0;c<h->nblk;c++) free(h->blk[c]);
        free(h->blk);
        h->blk=NULL; h->nblk=0; h->cap=0;
        int nb=(cap+LH_SLOTS-1)/LH_SLOTS;
        h->blk=malloc((size_t)nb*sizeof(int*));
        if(!h->blk){ fprintf(stderr,"out of memory: label hash\n"); exit(2); }
        h->nblk=nb; h->cap=cap;
        for(c=0;c<nb;c++){
            int cnt=cap-c*LH_SLOTS; if(cnt>LH_SLOTS) cnt=LH_SLOTS;
            h->blk[c]=malloc((size_t)cnt*sizeof(int));
            if(!h->blk[c]){ fprintf(stderr,"out of memory: label hash\n"); exit(2); }
        }
    }
    for(int c=0;c<h->nblk;c++){
        int cnt=cap-c*LH_SLOTS; if(cnt>LH_SLOTS) cnt=LH_SLOTS;
        for(int z=0;z<cnt;z++) h->blk[c][z]=0;
    }
    for(int i=0;i<n;i++){
        unsigned k=lbl_hash(lt_at(t,i)->name)%(unsigned)cap;
        while(*LHP(h,k)) k=(k+1)%(unsigned)cap;
        *LHP(h,k)=i+1;
    }
}
static int lh_get(LHash*h,int t,const char*n){
    if(!h->cap) return -1;
    unsigned cap=(unsigned)h->cap, k=lbl_hash(n)%cap;
    unsigned guard=0;
    while(*LHP(h,k)){
        if(++guard>cap+2) exit(90);           /* 哈希环：内部错误，诚实停机 */
        int i=*LHP(h,k)-1;
        if(!strcmp(lt_at(t,i)->name,n)) return i;
        k=(k+1)%(unsigned)cap;
    }
    return -1;
}
static void lh_put(LHash*h,int t,int i){
    if((long long)(i+1)*10 > (long long)h->cap*7){ lh_build(h,t,i+1); return; }
    unsigned cap=(unsigned)h->cap, k=lbl_hash(lt_at(t,i)->name)%(unsigned)cap;
    while(*LHP(h,k)){
        if(!strcmp(lt_at(t,*LHP(h,k)-1)->name,lt_at(t,i)->name)) return;   /* 先到先得 */
        k=(k+1)%(unsigned)cap;
    }
    *LHP(h,k)=i+1;
}
static int prev_label(const char*n){
    int i=lh_get(&LINK.PL_H,1,n);
    return i>=0?lt_at(1,i)->idx:-1;
}
static void add_label(const char*n,int idx){
    lt_at(0,LINK.NLAB)->name=(char*)atom_name(atom_intern(n)); lt_at(0,LINK.NLAB)->idx=idx;
    lh_put(&LINK.LBL_H,0,LINK.NLAB);
    LINK.NLAB++;
}
/* DEF-RELAX-01：本轮标签位置与上一轮逐项相同——布局定点的判据。标签位置相同，下一轮的布局
 * （由上一轮标签与弛豫标记决定）就与本轮相同。只比总槽数不够：总量相等的两套布局来回振荡时
 * 总槽数不变，标签位置却每轮不同。 */
static int labels_settled(void){
    if(LINK.NLAB!=LINK.NPLAB) return 0;
    for(int q=0;q<LINK.NLAB;q++) if(lt_at(0,q)->idx!=lt_at(1,q)->idx) return 0;
    return 1;
}
static void alias_add(const char*a,const char*b){
    GROW(LINK.ALIAS_NAMES,LINK.CAPALIAS_N,LINK.NALIAS,sizeof(char*));
    GROW(LINK.ALIAS_REAL,LINK.CAPALIAS_R,LINK.NALIAS,sizeof(char*));
    LINK.ALIAS_NAMES[LINK.NALIAS]=strdup(a); LINK.ALIAS_REAL[LINK.NALIAS]=strdup(b); LINK.NALIAS++;
}
static const char*alias_follow(const char*n){
    for(int i=0;i<LINK.NALIAS;i++) if(!strcmp(LINK.ALIAS_NAMES[i],n)) return LINK.ALIAS_REAL[i];
    return NULL;
}
/* 汇编文本的标签操作数位若全是数字（123 / -12）则是立即数，不是标签。 */
static int asm_is_num(const char*s){
    if(*s=='-'||*s=='+') s++;
    if(!*s) return 0;
    while(*s){ if(*s<'0'||*s>'9') return 0; s++; }
    return 1;
}
static void asm_undef(const char*lab){
    for(int i=0;i<ASM.NUNDEF_LBLS;i++) if(!strcmp(ASM.UNDEF_LBLS[i],lab)) return;
    if(ASM.NUNDEF_LBLS<32){ snprintf(ASM.UNDEF_LBLS[ASM.NUNDEF_LBLS],32,"%s",lab); ASM.NUNDEF_LBLS++; }
}
static int find_label(const char*n){
    int i=lh_get(&LINK.LBL_H,0,n);
    if(i>=0) return lt_at(0,i)->idx;
    const char*r=alias_follow(n);                       /* 弱别名链式跟随 */
    if(r){ i=lh_get(&LINK.LBL_H,0,r); if(i>=0) return lt_at(0,i)->idx; }
    return -1;
}

/* 解析 "LUI t0, 9" / "ADDI a0, t1, 3" / "LW t0, 0(sp)" / "SW t2, 4(sp)" / "JAL ra, main" / "BEQ t0, zero, _L1" */
static uint32_t asm_line(const char*line,int idx){
    /* 去前导空格 */
    while(*line==' '||*line=='\t') line++;
    char op[32];
    char b1[64],b2[64],b3[64];
    memset(b1,0,sizeof(b1));memset(b2,0,sizeof(b2));memset(b3,0,sizeof(b3));
    int nf=sscanf(line,"%31s",op); if(nf<1) return 0;
    /* 符号地址预处理（2026-11-22）：&name → 标签地址（idx*4 tryte），任意指令
       操作数通用。动机：函数指针取址若烘焙 gen 期常量，peephole 删指令后陈旧
       （qsort case8 cmp_char 44 vs 40 实证）；符号化在汇编期一次绑定。
       仅支持单 ADDI 装载（地址 < 3^13）；跨单元大地址分段符号化留链接器专项。 */
    char fixed[512]; fixed[0]=0;
    {
        const char*amp=strchr(line,'&');
        if(amp){
            char sym[128]; snprintf(sym,sizeof(sym),"%s",amp+1);
            char*end=sym; while(*end&&!isspace((unsigned char)*end)&&*end!=',')end++; *end=0;
            int la=find_label(sym);
            if(la<0){ fprintf(stderr,"[asm] unknown symbol &%s (line: %s)\n",sym,line); return 0; }
            char repl[64]; snprintf(repl,sizeof(repl),"%d",la*4);
            size_t off=(size_t)(amp-line);
            /* 0.1.20：不用 "%.*s"——guest 运行时 vsnprintf 曾不支持精度，
             * 会把 (int)off 当 char* 读（stage2 汇编首轮每行数万步的根因）。
             * 手工拼接并显式截断到 fixed 容量。 */
            size_t cap=sizeof(fixed)-1, w=0;
            if(off>cap) off=cap;
            memcpy(fixed,line,off); w=off;
            { size_t rl=strlen(repl); if(w+rl>cap) rl=cap-w;
              memcpy(fixed+w,repl,rl); w+=rl; }
            { const char*tail=amp+1+strlen(sym); size_t tl=strlen(tail);
              if(w+tl>cap) tl=cap-w; memcpy(fixed+w,tail,tl); w+=tl; }
            fixed[w]=0;
            line=fixed;                          /* 后续切分用替换后的行 */
        }
    }
    /* 用逗号切分操作数（注意 0(sp) 含括号无逗号，安全） */
    snprintf(ASM.CURASM,sizeof(ASM.CURASM),"%s",line);
    const char*rest=line+strlen(op); while(*rest==' ')rest++;
    char*ops[3]={b1,b2,b3}; int no=0; const char*p=rest;
    while(*p&&no<3){ while(*p==' ')p++; const char*q=p; while(*q&&*q!=',')q++;
        int L=q-p; memcpy(ops[no],p,L); ops[no][L]=0; no++; if(*q==','){p=q+1;}else break; }
    for(int i=0;i<no;i++){ char*t=ops[i]; while(*t==' ')t++; memmove(ops[i],t,strlen(t)+1); }

    const InstDef*d=find_inst(op);
    if(!d){
        /* 只在最终编码轮记账/报错：asm_line 每行会被走过三轮（行宽计数、弛豫预演、编码），
           三轮都记会把一行算成三条。返回 0 = NOP 维持前两轮的行宽推算。 */
        if(ASM.ASM_FINAL){
            fprintf(stderr,"[asm] unknown mnemonic: %s (line: %s)\n",op,line);
            if(ASM.NBADOP<4) snprintf(ASM.BADOP[ASM.NBADOP],sizeof(ASM.BADOP[0]),"%s",op);
            ASM.NBADOP++;
        }
        return 0;
    }
    /* 无操作数系统指令 */
    if(!strcmp(op,"ECALL")) return encI(O_SYSTEM,0,0,0,0);
    if(!strcmp(op,"FENCE.I")) return encI(O_FENCE,1,0,0,0);   /* ADR-05 */
    if(!strcmp(op,"FENCE")) return encI(O_FENCE,0,0,0,0);
    /* CSR（ADR-06 自动选区）：语法 CSRRW rd, rs1, csr / CSRRWI rd, uimm, csr */
    if(!strncmp(op,"CSRR",4)){
        static const char *cn[6]={"CSRRW","CSRRS","CSRRC","CSRRWI","CSRRSI","CSRRCI"};
        int k=-1; for(int q=0;q<6;q++) if(!strcmp(op,cn[q])){k=q;break;}
        if(k>=0){
            long csr=atol(ops[2]);
            if(csr>=4374){ fprintf(stderr,"CSR 地址 %ld 超出高区上限 4373（ADR-06）\n",csr); return 0; }
            int rd=reg_ck(ops[0],op);
            int srcv=(k>=3)?(int)atol(ops[1]):reg_ck(ops[1],op);
            if(rd<0||srcv<0) return 0;
            if(csr>=2187) return encI(O_SYSTEM,(int)csr-2187,srcv,2+k,rd);   /* 高区 */
            return encI(O_ZICSR,(int)csr,srcv,k,rd);                         /* 低区 */
        }
    }
    if(!strcmp(op,"EBREAK")) return encI(O_SYSTEM,0,0,1,0);

    /* A 扩展（FIX-ISA-PORT-02a）：LRW / SCW / AMO*。
     * 语法把**地址寄存器放在括号里**，与 LW/SW 的 `imm(rs1)` 同形：
     *     LRW    rd, (rs1)              读并建保留，rd = 旧值
     *     SCW    rd, rs2, (rs1)         条件写，rd = 成功标志（0/1）
     *     AMO*   rd, rs2, (rs1)         读改写，rd = 旧值
     * 为什么不走下面的通用 R 型路径：那里语法是 `op rd, rs1, rs2`、字段映射 rs1←ops[1]、
     * rs2←ops[2]；直接套会把**地址与源值换位**——编出来的字 VM 认得、也能解码，
     * 但读写的是错地址（比编不出来危险得多；与 TNOT 换位事故同族）。
     * 字段对齐 isa/isa.py:156-160 与 vm/vm.c:257：rs1=地址、rs2=源值、rd=旧值；
     * LRW 的 rs2 被 VM 忽略，写 0。 */
    if(d->op==O_ATOMIC){
        int wants = (!strcmp(op,"LRW"))? 2 : 3;      /* LRW 只有 rd,(rs1) */
        if(no!=wants){
            if(ASM.ASM_FINAL)
                fprintf(stderr,"[asm] %s 需要 %d 个操作数（%s），实得 %d（line: %s）\n",
                        op,wants, wants==2? "rd, (rs1)" : "rd, rs2, (rs1)", no, line);
            return 0;
        }
        int rd=reg_ck(ops[0],op);
        int rs2=0, rs1;
        if(wants==2){
            rs1=asm_paren_reg(ops[1],op);
        }else{
            rs2=reg_ck(ops[1],op);
            rs1=asm_paren_reg(ops[2],op);
        }
        if(rd<0||rs1<0||(wants==3&&rs2<0)) return 0;
        return encR(d->op,d->f2,rs2,rs1,d->fu,rd);
    }

    /* F 算术与比较（FIX-ISA-PORT-02b）：**操作数类别由指令决定，不由位置猜**——
     *   算术 FADD/FSUB/FMUL/FDIV：fd, fs1, fs2 全 freg；FSQRT 只有 fd, fs1（rs2 写 0）
     *   比较 FEQ/FLT/FLE：rd 是**整数**（结果是 0/1），fs1/fs2 是 freg
     * 档位（TF20/TF45）编在 funct2 里、由表给；同一条指令换个档位就是另一个格式常量，
     * VM 不报错、按错格式解释同一串 trit——所以 G 组按解码字段核对 funct2，不看名字。 */
    if(d->op==19){
        int two = (!strcmp(op,"FSQRT")||!strcmp(op,"FSQRT.S"));
        int want= two? 2 : 3;
        if(no!=want){ asm_nops(op,want,two?"fd, fs1":"fd, fs1, fs2",no,line); return 0; }
        int rd=freg_ck(ops[0],op), rs1=freg_ck(ops[1],op);
        int rs2= two? 0 : freg_ck(ops[2],op);
        if(rd<0||rs1<0||(!two&&rs2<0)) return 0;
        return encR(d->op,d->f2,rs2,rs1,d->fu,rd);
    }
    if(d->op==21){
        if(no!=3){ asm_nops(op,3,"rd, fs1, fs2（rd 为整数寄存器）",no,line); return 0; }
        int rd=reg_ck(ops[0],op), rs1=freg_ck(ops[1],op), rs2=freg_ck(ops[2],op);
        if(rd<0||rs1<0||rs2<0) return 0;
        return encR(d->op,d->f2,rs2,rs1,d->fu,rd);
    }
    /* F 访存与转换（FIX-ISA-PORT-02c）：同一个 opcode 20，靠 fmt 分家——
     *   fmt 1 = FLW 系（fd, imm(rs1)）：rd 是 freg，rs1 是整数地址寄存器
     *   fmt 2 = FSW 系（fs2, imm(rs1)）：源值是 freg，rs1 是整数地址寄存器
     *   fmt 0 = FCVT 系（两操作数）：FCVT.W / FCVT.W.T 是 freg→整数，
     *           FCVT.F 反过来（整数→freg）——**方向由名字定，不由位置猜**
     * 这三类**不进** fmt==1/2 的整数装载/存储硬编码名单：那张名单按整数 rd/rs2 编码，
     * 把 FLW 塞进去会走 encI(..., rd=整数名) —— 编出的字 VM 照样执行，读写的是 freg。
     * 名单保持「只装整数」，F 走自己的分支，锁 J 组静态断言名单里不出现 F 名。 */
    if(d->op==20){
        if(d->fmt==1){
            if(no!=2){ asm_nops(op,2,"fd, imm(rs1)",no,line); return 0; }
            int rd=freg_ck(ops[0],op);
            long imm=0; int rs1=asm_imm_reg(ops[1],&imm,op);
            if(rd<0||rs1<0) return 0;
            return encI(d->op,(int)imm,rs1,d->fu,rd);
        }
        if(d->fmt==2){
            if(no!=2){ asm_nops(op,2,"fs2, imm(rs1)",no,line); return 0; }
            int rs2=freg_ck(ops[0],op);
            long imm=0; int rs1=asm_imm_reg(ops[1],&imm,op);
            if(rs2<0||rs1<0) return 0;
            return encS(d->op,(int)imm,rs2,rs1,d->fu);
        }
        {
            if(no!=2){ asm_nops(op,2,"rd, rs1",no,line); return 0; }
            int f2i = (!strcmp(op,"FCVT.W")||!strcmp(op,"FCVT.W.T"));
            int rd  = f2i? reg_ck(ops[0],op)  : freg_ck(ops[0],op);
            int rs1 = f2i? freg_ck(ops[1],op) : reg_ck(ops[1],op);
            if(rd<0||rs1<0) return 0;
            return encR(d->op,d->f2,0,rs1,d->fu,rd);
        }
    }

    if(d->fmt==0){ /* R: op rd, rs1, rs2 */
        /* TNOT 特判：{11,funct=0,funct2=2} → encR(op, f2=2, rs2=0, rs1, funct=0, rd)。
           与 tri-isa.h TRI_ENC_R(TNOT_OP, TNOT_FUNCT2=2, 0, a, TNOT_FUNCT=0, d)
           逐参对齐——funct 走 2-trit 槽（trits7-8）、funct2 走 3-trit 槽
           （trits17-19），勿按直觉换位（换位即编成 {11,2,0}=TSEXT，~ 全废）。 */
        if(!strcmp(op,"TNOT")){
            int r1=reg_ck(ops[1],op), r0=reg_ck(ops[0],op);
            if(r1<0||r0<0) return 0;
            return encR(O_TLOGIC,2,0,r1,0,r0);
        }
        /* 单操作数 R 型（rd, rs1）：rs2 恒 0。与 TNOT 同理，不可落入通用三操作数路径
           ——那里的 ops[2] 越界会取到空串，find_reg 返回 -1 后 putf(-1) 编出脏字。 */
        if(!strcmp(op,"TNEG")||!strcmp(op,"TSEXT")||!strcmp(op,"TPACK")||!strcmp(op,"TUNPACK")){
            int rd=reg_ck(ops[0],op),rs1=(no>1)?reg_ck(ops[1],op):-1;
            if(no!=2||rd<0||rs1<0){
                fprintf(stderr,"[asm] %s 需要两个寄存器操作数 rd, rs1（line: %s）\n",op,line); return 0; }
            return encR(d->op,d->f2,0,rs1,d->fu,rd);
        }
        int rd=reg_ck(ops[0],op),rs1=reg_ck(ops[1],op),rs2=reg_ck(ops[2],op);
        if(no!=3||rd<0||rs1<0||rs2<0) return 0;
        return encR(d->op,d->f2,rs2,rs1,d->fu,rd);
    }
    if(d->fmt==1){ /* I: op rd, rs1, imm  or  LW rd, imm(rs1) */
        int rd=reg_ck(ops[0],op);
        /* 坑实录：装载助记符硬编码清单——LW4 漏名即 putf(-1) 崩（同 TNOT 缺
           ITAB 形；新指令要点两处名：ITAB + 本清单） */
        if(!strcmp(op,"LW")||!strcmp(op,"LH")||!strcmp(op,"LB")||!strcmp(op,"LBU")||!strcmp(op,"LHU")||!strcmp(op,"LW4")||!strcmp(op,"JALR")){
            /* imm(rs1) */
            char*par=strchr(ops[1],'('); long imm=0; int rs1=0; int rpar=0;
            if(par){ *par=0; imm=atol(ops[1]); char rr[32]; snprintf(rr,sizeof(rr),"%s",par+1);
                     char*rp=strchr(rr,')'); if(rp)*rp=0; rs1=reg_ck(rr,op); *par='('; rpar=1; }
            if(rd<0 || (rpar && rs1<0)) return 0;
            /* T10d/TC v2：LW r, off(s0)（帧相对）→ C-LWs。偏移门 ±1093 与
               全宽 imm7ok 一致：两宽度 imm 语义同为 7-trit 3 补码（VM
               sign_extend_imm），域内压缩即语义等价。 */
            if(tc_compact() && !strcmp(op,"LW") && rs1==TC_FP && tc_reg(rd)>=0
               && imm>=-IMM7_LIM && imm<=IMM7_LIM)
              return enc_tc(1, tc_reg(rd), (int)imm);
            return encI(d->op,(int)imm,rs1,d->fu,rd);
        }
        if(rd<0) return 0;
        long imm=atol(ops[2]);
        {   /* TC v2：ADDI rd, rs1, imm → C-ADDI（双寄存器窗内 ±40；
               rd==rs1 即自增形态，同格式表达） */
            int rs1v=reg_ck(ops[1],op);
            if(rs1v<0) return 0;
            if(tc_compact() && !strcmp(op,"ADDI") && tc_reg(rd)>=0 && tc_reg(rs1v)>=0
               && imm>=-40 && imm<=40)
              return enc_tc_addi(tc_reg(rd), tc_reg(rs1v), (int)imm);
            return encI(d->op,(int)imm,rs1v,d->fu,rd);
        }
    }
    if(d->fmt==2){ /* S/B */
        if(!strcmp(op,"SW")||!strcmp(op,"SH")||!strcmp(op,"SB")||!strcmp(op,"SW4")){
            int rs2=reg_ck(ops[0],op);
            char*par=strchr(ops[1],'('); long imm=0; int rs1=0; int rpar=0;
            if(par){ *par=0; imm=atol(ops[1]); char rr[32]; snprintf(rr,sizeof(rr),"%s",par+1);
                     char*rp=strchr(rr,')'); if(rp)*rp=0; rs1=reg_ck(rr,op); *par='('; rpar=1; }
            if(rs2<0 || (rpar && rs1<0)) return 0;
            /* TC v2：SW r, off(s0)（帧相对）→ C-SWs */
            if(tc_compact() && !strcmp(op,"SW") && rs1==TC_FP && tc_reg(rs2)>=0
               && imm>=-IMM7_LIM && imm<=IMM7_LIM)
              return enc_tc(2, tc_reg(rs2), (int)imm);
            return encS(d->op,(int)imm,rs2,rs1,d->fu);
        }
        /* branch: op rs1, rs2, label */
        int rs1=reg_ck(ops[0],op),rs2=reg_ck(ops[1],op);
        if(rs1<0||rs2<0) return 0;
        int lt=find_label(ops[2]);
        if(lt<0 && ASM.RELAX_MODE) lt=prev_label(ops[2]);   /* 计数期前向标签用上一轮布局 */
        if(lt<0 && ASM.ASM_FINAL && !asm_is_num(ops[2])) asm_undef(ops[2]);
        int imm=(lt>=0)?(lt-idx):atoi(ops[2]);
        /* T10d：BEQ/BNE rs, zero, lbl → C-BEQ/C-BNE（vs zero 形态；
           步距只在 label 已解析时压缩，数字操作数路径保持全宽） */
        int lim = br_window_slots();
        if(tc_compact() && rs2==0 && lt>=0 && tc_reg(rs1)>=0
           && imm>=-lim && imm<=lim)
          return enc_tc(!strcmp(op,"BEQ")?3:4, tc_reg(rs1), imm);
        /* ADR-16 长分支弛豫：全宽超窗 → 反条件 imm=2，assemble_all 在
           idx+1 插 JAL zero 承担长跳。
           成对反转必须用算术：本征方言的 ^ 是逐 trit XOR（1^1=2），
           宿主 gcc 的 d->fu^1 自举后把 BNE 编成 BLT（stage2 实证）。
           分支 funct 对：BEQ(0)↔BNE(1)、BLT(2)↔BGE(3)、BLTU(4)↔BGEU(5)。 */
        if(lt>=0 && (imm>lim || imm<-lim)){
            /* 坑实录（批次 8 strftime 6 分支 TRV2 实证）：标签槽若只在首次
             * 标记时写入 → 标签表随弛豫收敛移动后仍是旧值，展开 JAL 指向
             * 陈旧目标（差 2 槽=8 tryte，恰好跳过循环头检查 → 死循环）。
             * rlx_mark 每次发射都把标签槽刷新为当前标签表取值；新增标记才算命中。 */
            if(rlx_mark(ASM.RELAX_CUR,lt)) ASM.RELAX_HIT=1;
            int rev = (d->fu%2) ? d->fu-1 : d->fu+1;
            return encS(d->op,ASM.RELAX_MODE?2:imm,rs2,rs1,rev);
        }
        return encS(d->op,imm,rs2,rs1,d->fu);
    }
    if(d->fmt==3){ /* U/J */
        int rd=reg_ck(ops[0],op);
        if(rd<0) return 0;
        if(!strcmp(op,"JAL")){
            int lt=find_label(ops[1]);
            if(lt<0 && ASM.ASM_FINAL && !asm_is_num(ops[1])) asm_undef(ops[1]);
            if(getenv("TRV_LABEL_DEBUG") && !strcmp(ops[1],"ecvt"))
              fprintf(stderr,"[ecvt-call] idx=%d lt=%d\n",idx,lt);
            int imm=(lt>=0)?(lt-idx):atoi(ops[1]);
            if(lt<0 && getenv("TRV_ASM_DEBUG"))
              fprintf(stderr,"[asm-debug] idx=%d JAL %s 未命中（imm 落 atoi=%d）；LABS=%d 项\n",idx,ops[1],imm,LINK.NLAB);
            /* T-1.5 C-J/C-JAL（ADR-03）：rd∈{zero,ra}、标签已解析、
               槽距 ≤±2460（=imm9 ±9841 tryte ÷4）。超窗/数字操作数回退全宽。 */
            int cjlim = ASM.OUT_FMT_TRV2 ? 2460 : 2460;   /* imm9 tryte/槽同界 */
            (void)cjlim;
            if(tc_compact() && lt>=0 && (rd==ZERO || rd==RA)
               && imm>=-2460 && imm<=2460)
              return enc_tc_jump(rd==RA?1:0, imm);
            return encU(O_JAL,imm,rd);
        }
        return encU(d->op,atoi(ops[1]),rd);
    }
    if(d->fmt==5){ /* TC 压缩（T10d/TC v2）：汇编文本直写通道（测试/排查用）。
        * 自动压缩发射不走本路径——见 fmt==1/2 的 tc_compact() 选取点。
        * C-ADDI rd_s, rs1_s, imm4（三操作数，双窗口索引）；
        * C-LWs/C-SWs r_s, off7；C-BEQ/C-BNE r_s, delta7（数值步距）。 */
        if(d->fu==0 && no>=3)
          return enc_tc_addi(atoi(ops[0]), atoi(ops[1]), atoi(ops[2]));
        if(d->fu==5)
          return enc_tc_jump(atoi(ops[0]), atoi(ops[1]));   /* C-J/C-JAL link, delta9 */
        return enc_tc(d->fu, atoi(ops[0]), atoi(ops[1]));
    }
    return 0;
}

/* 导入单元代码行里的 &__str_<k> → &__strimp_<base+k>（2026-12-05 根修）。
 * k 是该 TRVO 自己的 STR 序号，base 是本单元首条 STR 在合并 STRSEG 里的下标。
 * 此前的做法是读 STR 记录时去改写「已在 TVO_OUT 里的行」——而 TRVO 的 STR 记录排在
 * FUNC 之前，本单元的代码行当时还不存在，于是永远错过自己的改名，反被后面导入的、
 * 恰好有同号 STR 的单元改错；没人改名的落到合并 STRSEG 的前缀（= 首个导入单元的串）。
 * 生产拓扑（libc + musl + rt）实测：rt 的 strerror/perror/"%s" 的 "(null)" 整体错位一格，
 * libc 的 OOM 提示变成 rt 的 "(null)"。只认 "&__str_" + 数字 + 非数字边界
 * （&__str_1 与 &__str_12 不互混；&__strimp_ 第 7 字符是 'i'，不会当成 &__str_）。
 * 返回新串并释放 line；无引用时原样返回 line。 */
static char*tvo_str_rename(char *line,int base){
    size_t cap=strlen(line); int nref=0; size_t i;
    for(i=0;i+7<=cap;i++)
        if(line[i]=='&'&&!strncmp(line+i,"&__str_",7)&&line[i+7]>='0'&&line[i+7]<='9') nref++;
    if(!nref) return line;
    cap+=16*(size_t)nref+1;
    char*out=malloc(cap); size_t w=0;
    for(i=0;line[i];){
        if(line[i]=='&'&&!strncmp(line+i,"&__str_",7)&&line[i+7]>='0'&&line[i+7]<='9'){
            int k=atoi(line+i+7);
            w+=(size_t)snprintf(out+w,cap-w,"&__strimp_%d",k+base);
            i+=7; while(line[i]>='0'&&line[i]<='9') i++;
            continue;
        }
        out[w++]=line[i++];
    }
    out[w]=0; free(line); return out;
}
/* 导出端归一：OUT 里的 &__strimp_<j> 写成 &__str_<j>（j 不变——导出的 STR 记录就是整份
 * STRSEG，j 即本文件的 STR 序号）。导入单元的函数是转发闭包（A5a），其代码在 OUT 里
 * 是 &__strimp_；不归一的话下游会把它当「已改名」跳过，落到错误地址。 */
static void tvo_export_line(const char*L,char*buf,size_t cap){
    size_t w=0;
    for(;*L&&w+1<cap;){
        if(L[0]=='&'&&!strncmp(L,"&__strimp_",10)&&w+8<cap){
            memcpy(buf+w,"&__str_",7); w+=7; L+=10; continue;
        }
        if(L[0]=='&'&&!strncmp(L,"&__strocc_",10)){
            int o=atoi(L+10);
            int k=(o>=0&&o<CG.NOCC&&CG.OCC_K[o]>=0)?CG.OCC_K[o]:0;
            int n=snprintf(buf+w,cap-w,"&__str_%d",k);
            if(n<0||(size_t)n>=cap-w) return;
            w+=(size_t)n;
            const char*d=L+10; while(*d>='0'&&*d<='9')d++;
            L=d;
            continue;
        }
        buf[w++]=*L++;
    }
    buf[w]=0;
}
/* 把行内所有 _L<数字> token 改写为 _X<seq>_<数字>（定义与引用同形，全改）。
 * 标签出现在两种位置：行首 "LABEL:" 与跳转目标操作数。数字边界用
 * 非字母数字判定，_L1 与 _L12 不会互混。 */
static char*tvo_relabel(const char*line){
    size_t cap=strlen(line)*2+32;
    char*out=malloc(cap); size_t w=0;
    for(size_t i=0;line[i];){
        if(line[i]=='_'&&line[i+1]=='L'&&isdigit((unsigned char)line[i+2])){
            size_t j=i+2;
            while(isdigit((unsigned char)line[j])) j++;
            /* 前一个字符不能是标识符字符（避免 xy_L1 误改） */
            int prev_id=(i>0)&&(isalnum((unsigned char)line[i-1])||line[i-1]=='_');
            if(!prev_id){
                int orign=atoi(line+i+2);        /* 原编号，保留进新名 */
                w+=(size_t)snprintf(out+w,cap-w,"_X%d_%d",LINK.TVO_SEQ,orign);
                i=j; continue;
            }
        }
        /* 转发闭包再导入：前一跳已改名的 _X<unit>_<rest> 局部标签必须再次换前缀，
         * 否则与本次另一函数刚生成的 _X<TVO_SEQ>_<n> 撞名（tail S2 拒同一标签定义两次）。 */
        if(line[i]=='_'&&line[i+1]=='X'&&isdigit((unsigned char)line[i+2])){
            size_t j=i+2;
            int prev_id=(i>0)&&(isalnum((unsigned char)line[i-1])||line[i-1]=='_');
            if(!prev_id){
                while(isdigit((unsigned char)line[j])) j++;
                if(line[j]=='_'){
                    j++;
                    while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
                    w+=(size_t)snprintf(out+w,cap-w,"_X%d_%.*s",LINK.TVO_SEQ,
                                        (int)(j-i-1),line+i+1);
                    i=j; continue;
                }
            }
        }
        out[w++]=line[i++];
    }
    out[w]=0;
    return out;
}
/* 用户源标签（C 的 goto 标签，如 musl memccpy/stpncpy 的 tail:）也须按单元改名：
 * 旧实现只改 _L<数字>，两个库单元各有 tail: 时 TRVO 导入后同一标签定义两次（tail S2 拒）。
 * 预扫收集本单元 LINE 里的用户标签，改写定义与分支/JAL zero 目标为 _X<seq>_<name>；
 * 仅分支/跳转目标改写，不碰 &符号取址与函数调用。 */
static int tvo_ulabel_gen(const char *s, size_t n){
    if(n<2||s[0]!='_') return 0;
    if(s[1]=='L'&&n>2&&isdigit((unsigned char)s[2])) return 1;
    if(s[1]=='X'&&n>2&&isdigit((unsigned char)s[2])) return 1;
    return 0;
}
static int tvo_ulabel_is_branch(const char *op){
    return !strcmp(op,"BEQ")||!strcmp(op,"BNE")||!strcmp(op,"BLT")||
           !strcmp(op,"BGE")||!strcmp(op,"BLTU")||!strcmp(op,"BGEU");
}
static char*tvo_ulabel_rename(char *line,char **labs,int nlabs){
    if(!labs||nlabs<=0) return line;
    char *p=line; while(*p==' '||*p=='\t') p++;
    size_t L=strlen(p);
    while(L&&(p[L-1]=='\n'||p[L-1]=='\r')) L--;
    if(L&&p[L-1]==':'){                       /* label definition */
        size_t i=0; while(i+1<L&&(isalnum((unsigned char)p[i])||p[i]=='_')) i++;
        if(i==L-1&&i>0){
            for(int k=0;k<nlabs;k++) if(strlen(labs[k])==i&&!strncmp(labs[k],p,i)){
                char buf[512];
                snprintf(buf,sizeof buf,"%.*s",(int)(p-line),line);
                size_t w=strlen(buf);
                snprintf(buf+w,sizeof(buf)-w,"_X%d_%s:",LINK.TVO_SEQ,labs[k]);
                return strdup(buf);
            }
        }
        return line;
    }
    char op[32]; int n=0;
    if(sscanf(p,"%31s%n",op,&n)<1) return line;
    int branch=tvo_ulabel_is_branch(op);
    int jal0=0;
    if(!strcmp(op,"JAL")){                     /* JAL zero, label = goto；JAL ra, fn 不改 */
        const char *q=p+3; while(*q==' '||*q=='\t') q++;
        if(!strncmp(q,"zero",4)&&(q[4]==','||q[4]==' '||q[4]=='\t')) jal0=1;
    }
    if(!branch&&!jal0) return line;
    /* 目标操作数必在行尾：匹配完整尾 token 是否属于本地标签集 */
    size_t e=L; while(e>0&&(p[e-1]==' '||p[e-1]=='\t')) e--;
    size_t b=e; while(b>0&&(isalnum((unsigned char)p[b-1])||p[b-1]=='_')) b--;
    if(b==e) return line;
    for(int k=0;k<nlabs;k++){
        size_t ln=strlen(labs[k]);
        if(ln==e-b&&!strncmp(labs[k],p+b,ln)){
            size_t pre=p-line+b;
            size_t need=pre+strlen("_X_")+ln+4+strlen(labs[k])+8;
            char *out=malloc(need); if(!out) return line;
            memcpy(out,line,pre); out[pre]=0;
            char tail[64]; snprintf(tail,sizeof tail,"_X%d_%s",LINK.TVO_SEQ,labs[k]);
            snprintf(out+pre,need-pre,"%s%.*s",tail,(int)(L-e),p+e);
            return out;
        }
    }
    return line;
}
/* 读一整行 TRVO 记录，不限长（GLOB 的 hex 初值可以很长；此前 fgets 的 1024 字缓冲把它
   截断，超长全局的初值后半段静默丢失）。返回 0 = EOF。行存 TVO_LINE（含换行）。 */
static int tvo_getline(FILE*fp){
    size_t n=0;
    for(;;){
        if(n+1024>=LINK.CAPTVO_LINE){ LINK.CAPTVO_LINE=LINK.CAPTVO_LINE?LINK.CAPTVO_LINE*2:4096; LINK.TVO_LINE=realloc(LINK.TVO_LINE,LINK.CAPTVO_LINE); }
        if(!fgets(LINK.TVO_LINE+n,1024,fp)){ if(!n) return 0; break; }
        n+=strlen(LINK.TVO_LINE+n);
        if(n&&LINK.TVO_LINE[n-1]=='\n') break;
    }
    return 1;
}
static void tvo_static_add(const char*name){
    if(LINK.NTVO_ST>=LINK.CAPTVO_ST){ LINK.CAPTVO_ST=LINK.CAPTVO_ST?LINK.CAPTVO_ST*2:16; LINK.TVO_ST=realloc(LINK.TVO_ST,(size_t)LINK.CAPTVO_ST*64); }
    snprintf(LINK.TVO_ST+64*LINK.NTVO_ST,64,"%s",name); LINK.NTVO_ST++;
}
static int tvo_static_idx(const char*s,size_t n){
    for(int k=0;k<LINK.NTVO_ST;k++) if(strlen(LINK.TVO_ST+64*k)==n&&!strncmp(LINK.TVO_ST+64*k,s,n)) return k;
    return -1;
}
static char*tvo_static_rename(char *line){
    if(!LINK.NTVO_ST) return line;
    size_t cap=strlen(line); int hit=0; size_t i,j;
    for(i=0;line[i];){
        if(isalnum((unsigned char)line[i])||line[i]=='_'){ j=i; while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
            if(tvo_static_idx(line+i,j-i)>=0) hit++; i=j; } else i++;
    }
    if(!hit) return line;
    cap+=32*(size_t)hit+1;
    char*out=malloc(cap); size_t w=0;
    for(i=0;line[i];){
        if(isalnum((unsigned char)line[i])||line[i]=='_'){ j=i; while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
            int k=tvo_static_idx(line+i,j-i);
            if(k>=0) w+=(size_t)snprintf(out+w,cap-w,"_XF%d_%s",LINK.TVO_UNIT,LINK.TVO_ST+64*k);
            else { memcpy(out+w,line+i,j-i); w+=j-i; }
            i=j; continue; }
        out[w++]=line[i++];
    }
    out[w]=0; free(line); return out;
}
/* GLOB 记录解析：<name> <tylen> <ty（含空白）> <size> <align> <hex>。类型字段带长度前缀，
 * 不再按空白分词；尺寸/对齐随记录走。 */
static int tvo_glob_parse(char *line,char *name,size_t ncap,char **ty,int *size,int *align,char **hex){
    char *p=line; while(*p&&*p!=' ') p++; while(*p==' ') p++;     /* 跳过关键字 */
    char *nm=p; while(*p&&*p!=' ') p++; if(!*p) return 0; *p++=0;
    snprintf(name,ncap,"%s",nm);
    while(*p==' ') p++;
    if(!(*p>='0'&&*p<='9')) return 0;
    int tylen=atoi(p); while(*p>='0'&&*p<='9') p++;
    while(*p==' ') p++;
    if(tylen<=0||strlen(p)<(size_t)tylen) return 0;
    *ty=p; p+=tylen; if(*p!=' ') return 0; *p=0;                  /* 类型串在此截断 */
    p++; while(*p==' ') p++;
    if(!(*p>='0'&&*p<='9')) return 0;
    *size=atoi(p); while(*p>='0'&&*p<='9') p++;
    while(*p==' ') p++;
    if(!(*p>='0'&&*p<='9')) return 0;
    *align=atoi(p); while(*p>='0'&&*p<='9') p++;
    while(*p==' ') p++;
    *hex=p;
    size_t L=strlen(p); while(L&&(p[L-1]=='\n'||p[L-1]=='\r')) p[--L]=0;
    return 1;
}
/* FUNC <name> <nparams> [v] [static] 的手工扫描：guest 运行库的 sscanf 是极简实现
 * （无 %c/%n），用它会令自举 stage1 与宿主行为分叉（L3 stage2 实测 exit 2）。
 * 返回 -1 = 坏记录；0 = 有效；1 = 有效且 static。*variadic 写 0/1（可传 NULL 忽略）。
 * 不用位标志：本征方言里 & 是逐 trit 取 min，1 & 4 == 1——按位判标志在 guest 上恒真
 * （2026-12-05 实测：导入函数全被当成 static 改名，sprintf/printf 全部 undefined reference）。 */
static int tvo_func_flags(const char*line,char*rname,size_t rcap,int*variadic){
    const char*q=strchr(line,' ');              /* "FUNC" 之后 */
    if(!q) return -1;
    while(*q==' ') q++;                         /* 名字（标识符，无空白） */
    const char*nm=q; while(*q&&*q!=' ') q++;
    size_t nl=(size_t)(q-nm);
    if(!nl||nl>=100||!*q) return -1;
    if(rcap) { memcpy(rname,nm,nl); rname[nl]=0; }
    if(variadic) *variadic=0;
    while(*q==' ') q++;                         /* 形参数（以 PARAM 记录为准，这里只越过） */
    int np=atoi(q); while(*q>='0'&&*q<='9') q++;
    (void)np;
    while(*q==' '||*q=='\t') q++;
    if(q[0]=='v'&&(q[1]==0||q[1]==' '||q[1]=='\t'||q[1]=='\n'||q[1]=='\r')){
        if(variadic) *variadic=1;
        q++; while(*q==' '||*q=='\t') q++;
    }
    if(!strncmp(q,"static",6)&&(q[6]==0||q[6]==' '||q[6]=='\t'||q[6]=='\n'||q[6]=='\r')) return 1;
    return 0;
}
/* .trvo 的 PARAM 记录按到达顺序先收进这样的表（DEF-TRVO-PARAM-01）：收的时候不按下标定位，
 * ENDFUNC 时核对下标集合恰为 0..n-1，再按实际个数建形参表。 */
typedef struct { int idx; char *name; char *ty; } TvoPRec;
/* PARAM <i> <name> <tylen> <ty>（类型带长度前缀，同 GLOB）拆解，在 line 上原地切断。
 * 返回 0 = 记录坏（下标 / 长度不是十进制整数、缺名字、类型长度不符）。 */
static int tvo_param_parse(char *line,TvoPRec *pr){
    char *q=line+6;
    if(!(*q>='0'&&*q<='9')) return 0;
    pr->idx=atoi(q); while(*q>='0'&&*q<='9') q++; while(*q==' ') q++;
    pr->name=q; while(*q&&*q!=' ') q++; if(!*q) return 0; *q++=0;
    while(*q==' ') q++;
    if(!(*q>='0'&&*q<='9')) return 0;
    int tl=atoi(q); while(*q>='0'&&*q<='9') q++; while(*q==' ') q++;
    if(tl<=0||strlen(q)<(size_t)tl) return 0;
    pr->ty=q; q[tl]=0;
    return 1;
}
static void tvo_import(const char*path){
    FILE*fp=fopen(path,"r"); if(!fp){perror(path);exit(1);}
    if(!tvo_getline(fp)||strncmp(LINK.TVO_LINE,"TRVO",4)!=0){
        fprintf(stderr,"link error: %s is not TRVO\n",path); exit(1);
    }
    int tvo_variadic=0;          /* 当前 FUNC 行的变参标志（FUNC name nparams [v] [static]） */
    int str_base=CG.NSTR;           /* 本单元首条 STR 在合并 STRSEG 里的下标（tvo_str_rename） */
    char *gname=NULL;            /* 最近一条被接受的 GLOB 的名字副本（RELOC 记录归属它） */
    /* LBLBASE 死码清理（2026-11-22 A5b）：主流程 LBL=0 重置令导入端续接失效
     * （防冲突实际靠 tvo_relabel 的 _X<seq>_ 改写）。格式字段保留兼容旧文件，
     * 导入端不再累加。 */
    LINK.NTVO_ST=0; LINK.TVO_UNIT++;       /* 每个导入单元一个 static 函数命名空间 */
    /* 预扫一遍，先收齐本单元全部 static 函数名与用户源标签（goto label）。
     * static 改名靠「已登记的名字表」逐行匹配，单遍流式导入只认得出向后引用
     * （2026-12-05 实测：插桩 libc 的 hs_take→hs_app；现已同时改为硬错误，见 asm_line 的 ASM_FINAL）。
     * 用户标签（非 _L/_X 生成名）也要按单元改名：musl memccpy/stpncpy 都有 tail:。 */
    char **ulabs=NULL; int nulabs=0, culabs=0;
    while(tvo_getline(fp)){
        if(!strncmp(LINK.TVO_LINE,"FUNC ",5)){
            char sn[224];
            if(tvo_func_flags(LINK.TVO_LINE,sn,sizeof sn,NULL)==1) tvo_static_add(sn);
        } else if(!strncmp(LINK.TVO_LINE,"LINE ",5)){
            char *q=LINK.TVO_LINE+5;
            size_t L=strlen(q);
            while(L&&(q[L-1]=='\n'||q[L-1]=='\r')) q[--L]=0;
            if(L>1&&q[L-1]==':'){
                size_t i=0; while(i+1<L&&(isalnum((unsigned char)q[i])||q[i]=='_')) i++;
                if(i==L-1&&i>0&&!tvo_ulabel_gen(q,i)){
                    int dup=0;
                    for(int k=0;k<nulabs;k++) if(strlen(ulabs[k])==i&&!strncmp(ulabs[k],q,i)){dup=1;break;}
                    if(!dup){
                        if(nulabs>=culabs){ culabs=culabs?culabs*2:16; ulabs=realloc(ulabs,(size_t)culabs*sizeof(char*)); }
                        char *cp=malloc(i+1); memcpy(cp,q,i); cp[i]=0; ulabs[nulabs++]=cp;
                    }
                }
            }
        }
    }
    fclose(fp); fp=fopen(path,"r"); if(!fp){perror(path);exit(1);}
    if(!tvo_getline(fp)||strncmp(LINK.TVO_LINE,"TRVO",4)!=0){
        fprintf(stderr,"link error: %s is not TRVO\n",path); exit(1);
    }
    while(tvo_getline(fp)){
        char *line=LINK.TVO_LINE;
        if(!strncmp(line,"GLOBW ",6)||!strncmp(line,"GLOB ",5)){
            /* GLOBW 弱全局（2026-11-22 A6 顺延）：主单元已有强初始化（AST init 非空）
               → 弱定义与 hex 数据整体让位（不注册回填，防覆盖强值）；否则同 GLOB。 */
            int weak=line[4]=='W';
            char name[128]; char *ty,*hex; int size=0,align=0;
            gname=NULL;
            if(!tvo_glob_parse(line,name,sizeof name,&ty,&size,&align,&hex)){
                fprintf(stderr,"link error: 坏的 GLOB 记录（%s）\n",path); exit(1);
            }
            Global*exg=global_find(name);
            int yield_=weak&&exg&&exg->init;
            if(!weak&&exg&&exg->init&&hex[0]){
                fprintf(stderr,"link error: duplicate global '%s'（主单元有初始化，导入单元亦有数据）\n",name);
                exit(1);
            }
            if(yield_) continue;
            {   /* 语义类型从 TRVO 线上的类型串取（导入导出是类型串的合法通道）；主单元已有同名对象时不重取 */
                Global*ig=global_add(name,ty,size,NULL,exg?NULL:type_from_string(CX.types,ty,struct_type_cb)); /* TRV-TY-EXEMPT: trvo TRVO 导入解码（既定编解码边界） C4 */
                if(ig){ ig->ext_size=size; if(align>0) ig->align=align; } }
            if(hex[0]){
                GROW(CG.TVO_GNAME,CG.CAPTGN,CG.NTG,sizeof(char*));
                GROW(CG.TVO_GHEX,CG.CAPTGH,CG.NTG,sizeof(char*));
                CG.TVO_GNAME[CG.NTG]=strdup(name); CG.TVO_GHEX[CG.NTG]=strdup(hex); CG.NTG++;
            }
            gname=strdup(name);
        } else if(!strncmp(line,"RELOC ",6)){
            int off=0,add=0; char sym[128];
            if(!gname) continue;                 /* 让位的弱全局：其重定位一并作废 */
            if(sscanf(line,"RELOC %d %127s %d",&off,sym,&add)!=3){
                fprintf(stderr,"link error: 坏的 RELOC 记录（%s）\n",path); exit(1);
            }
            int si=-1; char *gs=NULL;
            if(!strncmp(sym,"__str_",6)) si=str_base+atoi(sym+6);   /* 本单元 STR 序号 → 合并下标 */
            else gs=tvo_static_rename(strdup(sym));   /* 引用的是本单元的 static 函数时随 FUNC 记录一起改名（M2-3a B4） */
            GROW(SYM.RELOC,SYM.CAPRELOC,SYM.NRELOC,TReloc);
            SYM.RELOC[SYM.NRELOC].gname=gname; SYM.RELOC[SYM.NRELOC].off=off; SYM.RELOC[SYM.NRELOC].stridx=si;
            SYM.RELOC[SYM.NRELOC].gsym=gs; SYM.RELOC[SYM.NRELOC].addend=add; SYM.NRELOC++;
        } else if(!strncmp(line,"ALIAS ",6)){
            char an[128],rn[128];
            if(sscanf(line,"ALIAS %127s %127s",an,rn)==2) alias_add(an,rn);
        } else if(!strncmp(line,"STR ",4)){
            int len; if(sscanf(line,"STR %d",&len)==1){
                char *buf=malloc((size_t)len+1);
                const char*hex=line+4; while(*hex==' ')hex++;
                while(*hex>='0'&&*hex<='9')hex++;      /* 跳过长度字段 */
                while(*hex==' ')hex++;                  /* 长度后空格 */
                for(int k=0;k<len;k++){
                    unsigned b; sscanf(hex+2*k,"%2x",&b); buf[k]=(char)b;
                }
                /* 字符串符号化（2026-11-22 §5.7）：本单元代码里的 &__str_k 在读到 LINE 记录时
                   由 tvo_str_rename 改成 &__strimp_<str_base+k>（2026-12-05 根修，见其注释）。
                   STRBASE 同步预留，防与主单元字符串重叠（主 assign_strings 从推进后的
                   STRBASE 起分配）。 */
                GROW(CG.STRSEG,CG.CAPSTR,CG.NSTR,char*); GROW(CG.STRLEN,CG.CAPSTRLEN,CG.NSTR,int);
                CG.STRSEG[CG.NSTR]=buf; CG.STRLEN[CG.NSTR]=len; CG.NSTR++;
                CG.IMPORT_STR_BYTES += len;
            }
        } else if(!strncmp(line,"FUNC ",5)){
            char rname[224]; int tvo_static=0;
            int tvo_ff=tvo_func_flags(line,rname,sizeof rname,&tvo_variadic);
            if(tvo_ff<0) continue;
            tvo_static = tvo_ff==1;
            if(tvo_static){             /* 改名 _XF<unit>_<name>（名字已在预扫里登记），其 LINE 记录里的引用同改 */
                char mn[224]; snprintf(mn,sizeof mn,"_XF%d_%s",LINK.TVO_UNIT,rname);
                snprintf(rname,sizeof rname,"%s",mn);
            }
            {   /* 体首行插函数标签：assemble_all 的标签扫描靠它定位 */
                char lab[232]; snprintf(lab,sizeof(lab),"%s:",rname);
                GROW(LINK.TVO_OUT,LINK.CAPTVO,LINK.NTVO,char*); LINK.TVO_OUT[LINK.NTVO++]=strdup(lab);
            }
            LINK.TVO_SEQ++;                         /* 每个导入单元一个标签命名空间 */
            for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),rname)){
                fprintf(stderr,"link error: duplicate function '%s' (%s)\n",rname,path);
                exit(1);
            }
            Node*f=nnew(N_FUNC); f->fx->rettype=strdup("int"); f->s=strdup(rname);
            f->fx->variadic=tvo_variadic;         /* 调用点据此建 t6 变参数块 */
            f->fx->is_static=tvo_static;          /* 再导出时保留标记（转发闭包） */
            /* 形参表按实际个数建（同 parse_decl 的 2026-12-09 省堆；fx 负载零初始化）。
             * DEF-TRVO-PARAM-01：原先「下标 ≥ 32 硬报错」是定长表时代的遗留（37a16c5）——表自 1af180d 起按需
             * 增量分配，导出侧也不拦：编译器能编 200 个形参的函数，同一个单元 -l 导入时却被拒。
             * 现在记录先按到达顺序收进 prc，ENDFUNC 时核对下标恰为 0..n-1（坏记录 / 缺号 / 重号 / 越界都硬报错，
             * 不像以前把坏记录 continue 掉）；文件里的下标不拿来当分配尺寸。 */
            f->fx->fbody=NULL;                   /* 体在 TVO_OUT */
            {   TvoPRec *prc=NULL; int nprc=0, cprc=0;
                while(tvo_getline(fp)){
                    line=LINK.TVO_LINE;
                    if(!strncmp(line,"PARAM ",6)){
                        GROW(prc,cprc,nprc,TvoPRec);
                        if(!tvo_param_parse(line,&prc[nprc])){
                            fprintf(stderr,"link error: 坏的 PARAM 记录（%s：%s）\n",path,rname); exit(1);
                        }
                        prc[nprc].name=strdup(prc[nprc].name); prc[nprc].ty=strdup(prc[nprc].ty); nprc++;
                    } else if(!strncmp(line,"LINE ",5)){
                        char *src_line=strdup(line+5);
                        size_t L=strlen(src_line);
                        while(L&&(src_line[L-1]=='\n'||src_line[L-1]=='\r')) src_line[--L]=0;
                        GROW(LINK.TVO_OUT,LINK.CAPTVO,LINK.NTVO,char*);
                        { char *rl=tvo_relabel(src_line); rl=tvo_ulabel_rename(rl,ulabs,nulabs);
                        LINK.TVO_OUT[LINK.NTVO++]=tvo_str_rename(tvo_static_rename(rl),str_base); }
                    } else if(!strncmp(line,"ENDFUNC",7)) break;
                }
                if(nprc>0){
                    f->fx->params =calloc((size_t)nprc+1,sizeof(char*));
                    f->fx->ptypes=calloc((size_t)nprc+1,sizeof(char*));
                    if(!f->fx->params||!f->fx->ptypes){
                        fprintf(stderr,"trirv_cc: out of memory（形参表 %s）\n",rname); exit(125); }
                    int bad=0;
                    for(int a=0;a<nprc;a++){
                        int pi=prc[a].idx;
                        if(pi<0||pi>=nprc||f->fx->params[pi]) bad=1;
                        else { f->fx->params[pi]=prc[a].name; f->fx->ptypes[pi]=prc[a].ty; }
                    }
                    if(bad){
                        fprintf(stderr,"link error: %s：%s 的 PARAM 记录下标不合法（%d 条记录须恰为 0..%d）\n",
                                path,rname,nprc,nprc-1);
                        exit(1);
                    }
                    f->fx->nparams=nprc;
                }
                free(prc);
            }
            symfn_add_ast(f, SYMFN_IMPORT);
        } else if(!strncmp(line,"END",3)) break;
    }
    fclose(fp);
    for(int z=0;z<nulabs;z++) free(ulabs[z]);
    free(ulabs);
}

/* M3-04-γ：deferred 预扫。下降时不可解析的名字（非局部/形参/FNS/PROTOS/GLOB/
 * typedef/enum/syscall/builtin）→ 整函数 deferred。保守：宁可多延迟，不静默错编。 */
static int defer_name_known(const char*n,char**locals,int nloc,NodeFuncExt*fx){
    if(!n||!*n) return 1;
    if(!strcmp(n,"(*target)")||!strcmp(n,"__builtin_tri_lit")) return 1;
    for(int i=0;i<nloc;i++) if(locals[i]&&!strcmp(locals[i],n)) return 1;
    if(fx) for(int p=0;p<fx->nparams;p++) if(fx->params[p]&&!strcmp(fx->params[p],n)) return 1;
    for(int i=0;i<SYM.NFN;i++) if(symfn_name(i)&&!strcmp(symfn_name(i),n)) return 1;
    /* M3-04-δ 根修：`()` 声明的原型不算「签名已知」——PROTNP<0 表示形参个数未知，
     * 变参标志/返回签名要等 TRVO 导入后才由 FNS 给出（fn_is_variadic 优先查 FNS）。
     * 流式下降发生在导入之前，若按原型表把 `int sprintf();` 当定参，调用点不建
     * t6 变参块 → 被调方 va_list 读垃圾（varargs a2 实测 "(null)0"）。整函数延后。 */
    for(int i=0;i<SYM.NPROT;i++)
        if(SYM.PROTOS[i]&&!strcmp(SYM.PROTOS[i],n)&&SYM.PROTNP[i]>=0) return 1;
    if(global_find(n)) return 1;
    if(typedef_find(n)) return 1;
    { tri_wide v; if(named_const(n,&v)) return 1; }
    if(is_syscall_name(n)) return 1;
    return 0;
}
static void defer_collect_locals(Node*n,char***arr,int*cap,int*cnt){
    if(!n) return;
    if(n->k==N_DECL&&n->dx&&n->dx->dnames){
        for(int i=0;i<n->dx->ndecls;i++){
            const char*dn=n->dx->dnames[i];
            if(!dn) continue;
            if(*cnt>=*cap){
                int nc=*cap?*cap*2:32;
                char**na=realloc(*arr,(size_t)nc*sizeof(char*));
                if(!na){ fprintf(stderr,"trirv_cc: out of memory（defer locals）\n"); exit(125); }
                *arr=na; *cap=nc;
            }
            (*arr)[(*cnt)++]= (char*)dn;
        }
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) defer_collect_locals(all[i],arr,cap,cnt);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) defer_collect_locals(n->lx->items[i],arr,cap,cnt);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) defer_collect_locals(n->cx->args[i],arr,cap,cnt);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) defer_collect_locals(n->dx->dinit[i],arr,cap,cnt);
}
static int defer_walk_unknown(Node*n,char**locals,int nloc,NodeFuncExt*fx){
    if(!n) return 0;
    if((n->k==N_VAR||n->k==N_CALL)&&n->s&&!defer_name_known(n->s,locals,nloc,fx)){
        if(getenv("TRV_DEFER_DEBUG")) fprintf(stderr,"[defer-name] %s\n",n->s);
        return 1;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(defer_walk_unknown(all[i],locals,nloc,fx)) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(defer_walk_unknown(n->lx->items[i],locals,nloc,fx)) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(defer_walk_unknown(n->cx->args[i],locals,nloc,fx)) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(defer_walk_unknown(n->dx->dinit[i],locals,nloc,fx)) return 1;
    return 0;
}
static int defer_scan(Node*fbody,NodeFuncExt*fx){
    char**loc=NULL; int cap=0,n=0;
    defer_collect_locals(fbody,&loc,&cap,&n);
    int r=defer_walk_unknown(fbody,loc,n,fx);
    free(loc);
    return r;
}
static void scan_undef_node(Node*n,int *nundef,char (*names)[64]){
    if(!n) return;
    switch(n->k){
    case N_CALL:
        if(!is_syscall_name(n->s) && strncmp(n->s,"(*target)",9)!=0){
            int known=0;
            /* __builtin_tri_lit：gen 期直发内建（2026-11-23），非外部符号——
               本遍历与 gen 各走各的 AST（双点白名单教训，同 tinycc
               tri_patch_symbol/tri_sym_final），漏一点即 undefined reference。 */
            if(!strcmp(n->s,"__builtin_tri_lit")) known=1;
            const char*real=alias_follow(n->s);
            for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),n->s)){known=1;break;}
            if(!known && real){
                for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),real)){known=1;break;}
            }
            if(!known){
                for(int i=0;i<LINK.NUNDEF_PARAMS;i++)
                    if(!strcmp(LINK.UNDEF_PARAMS[i],n->s)){known=1;break;}
            }
            if(!known && global_find(n->s)) known=1;   /* 全局变量（函数指针表） */
            /* 扫描运行于 gen_func 之后：findloc 恰覆盖本函数形参+局部——
               fn-ptr 局部（如 int (*lp)(int)）作被调目标由此合法化 */
            /* 扫描运行于 gen_func 之后：本函数任意作用域的局部都算已知
               （不能只用当前 CUR_SCOPE——块内局部在 gen_stmt 返回后已离开视野） */
            if(!known && findloc_any(n->s)) known=1;
            if(!known && (*nundef)<60){
                snprintf(names[*nundef],64,"%s",n->s);
                (*nundef)++;
            }
        }
        for(int i=0;i<n->cx->nargs;i++) scan_undef_node(n->cx->args[i],nundef,names);
        return;
    default:
        break;                                   /* 其余节点：只递归子节点 */
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) scan_undef_node(all[i],nundef,names);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) scan_undef_node(n->lx->items[i],nundef,names);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) scan_undef_node(n->cx->args[i],nundef,names);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) scan_undef_node(n->dx->dinit[i],nundef,names);
}

/* M3-04-δ：函数级 Parse→Lower→Emit→Free（parse 期与非 deferred 路径共用）。
 * RFC-M4-04：入参改为符号表下标；C 模式经 symfn_ast 取 AST N_FUNC，--hir 模式经
 * symfn_hr 取 HirlRec，不再伪造 N_FUNC/N_BLOCK 假 AST。 */
static void lower_function_now(int fnsidx){
    int prev=CG.CUR_LOWER_FN;
    Node *f = HIR_INPUT_MODE ? NULL : symfn_ast(fnsidx);
    HirlRec *rec = HIR_INPUT_MODE ? symfn_hr(fnsidx) : NULL;
    const char *fname = symfn_name(fnsidx);
    CG.CUR_LOWER_FN=fnsidx;
    CG.CUR_FRAME=0;                       /* M3-3c：本函数未算出帧大小前为未知 */
    rec_block_begin();
    emit_label(fname);                    /* 函数入口标签（旧主循环在 gen 前发射） */
    if(HIR_INPUT_MODE){
        gen_func_hir(rec);
    } else {
        if(!f || !f->fx || !f->fx->fbody){
            fprintf(stderr,"trirv_cc: internal: lower_function_now 找不到函数 AST '%s'\n", fname?fname:"?");
            exit(1);
        }
        if(!ast_depth_ok(f->fx->fbody)){
            fprintf(stderr,"AST too deep (>%d) in function '%s'\n",AST_DEPTH_MAX,fname?fname:"?");
            exit(1);
        }
        gen_func(f);
    }
    /* 不在此 err_gate：流式下降把 gen 插进 parse 流，若在第一个 gen 期诊断后
       立刻退出，会截断后续函数的解析期诊断（多错误恢复契约要求一次报全）。
       产物安全由 parse_program 之后的统一 err_gate 保证——它在任何写出之前。 */
    goto_check();
    if(!CG.IS_TRVO && !HIR_INPUT_MODE){
        static char undef_names[64][64];
        int nundef=0;
        const char **pset=malloc(sizeof(char*)*(size_t)(f->fx->nparams?f->fx->nparams:1));
        for(int p=0;p<f->fx->nparams;p++) pset[p]=f->fx->params[p];
        LINK.UNDEF_PARAMS=pset; LINK.NUNDEF_PARAMS=f->fx->nparams;
        scan_undef_node(f->fx->fbody,&nundef,undef_names);
        if(nundef){
            for(int u=0;u<nundef;u++){
                if(CG.NPEND_UNDEF>=CG.CAPPEND_UNDEF){
                    int nc=CG.CAPPEND_UNDEF?CG.CAPPEND_UNDEF*2:16;
                    CG.PEND_UNDEF_NAME=realloc(CG.PEND_UNDEF_NAME,(size_t)nc*sizeof(char*));
                    CG.PEND_UNDEF_FN=realloc(CG.PEND_UNDEF_FN,(size_t)nc*sizeof(char*));
                    if(!CG.PEND_UNDEF_NAME||!CG.PEND_UNDEF_FN){
                        fprintf(stderr,"trirv_cc: out of memory（pending undef）\n"); exit(125);
                    }
                    CG.CAPPEND_UNDEF=nc;
                }
                CG.PEND_UNDEF_NAME[CG.NPEND_UNDEF]=strdup(undef_names[u]);
                CG.PEND_UNDEF_FN[CG.NPEND_UNDEF]=strdup(f->s);
                CG.NPEND_UNDEF++;
            }
        }
        free(pset);
    }
    if(!HIR_INPUT_MODE){
        ast_release(f->fx->fbody,1);          /* Node 先死（记录已生成） */
        ast_release_flush();
        /* M3-04-3a-2：函数体负载的 Arena 在这里整体回收。保留的根节点（keep=1）的
           lx/cx/dx 指针仍指向 Arena 内的负载——Arena 销毁前必须先清（子节点已由
           ast_release 释放；根节点的 lx 数组也已由 flush 归还）。fbody 本体保留在 heap，
           "本单元有体"的判据不变。deferred 函数在最终 lower 时走同一路径。 */
        if(f->fx->fbody){ f->fx->fbody->lx=NULL; f->fx->fbody->cx=NULL; f->fx->fbody->dx=NULL; }
        if(f->fx->ext_arena){ arena_destroy(f->fx->ext_arena); free(f->fx->ext_arena); f->fx->ext_arena=NULL; }
    }
    rec_block_end_keep(fnsidx);
    /* M3-04-2a：本函数的 VMT/VOLP 侧表条目随下降结束失效（键是常驻 N_FUNC，
       但条目只有 gen_func 消费）。 */
    if(f){ vmt_drop_fn(f); volp_drop_fn(f); }
    /* M3-04-δ 根修：LOC 只在 gen 期内有效。流式下降把 gen 插进 parse 流，
       不清空则后续函数解析期的 expr_type_calc(N_VAR) 会先命中上一函数残留的
       LocVar（实测：stdckdint.h 的 tri_ckd_put_ull 形参 r 遮蔽 main 的 int r，
       _Generic 控制类型被算成 unsigned long long*）。清空即恢复「解析期查名
       走 PTYPES、gen 期走 LOC」的旧不变式。 */
    CG.NLOC=0;
    CG.CUR_LOWER_FN=prev;
}
/* M3-04-δ：按 FNS 序重编号本地 _L 标签（恢复旧编号，保 TRVO 字节恒等）。
 * 依据 newlbl 的创建序（LBL_SEQ）：旧实现 pass1 按 FNS 序创建标签。 */
static void relabel_fns_order(int nfn){
    if(!CG.NLBL_SEQ){ hir_verify_stage(NULL,HIR_S1_ORD,&HIRV_DG_RELBL); return; }   /* 早退分支也要过钩子：名单内必调 */
    int natom=CG.NATOM;
    int *map=malloc(sizeof(int)*(size_t)(natom?natom:1));
    if(!map){ fprintf(stderr,"trirv_cc: out of memory（标签重编号）\n"); exit(125); }
    for(int i=0;i<natom;i++) map[i]=-1;
    int seq=0;
    for(int fn=0;fn<nfn;fn++)
        for(int k=0;k<CG.NLBL_SEQ;k++){
            if(CG.LBL_SEQ_FN[k]!=fn) continue;
            int old=CG.LBL_SEQ_ATOM[k];
            if(old<0||old>=natom||map[old]>=0) continue;
            char b[32]; snprintf(b,sizeof(b),"_L%d",++seq);
            map[old]=atom_intern(b);
        }
    for(int b=0;b<2;b++){
        RecBlock *arr=b?CG.FBLOCKS:CG.BLOCKS;
        int n=b?CG.NFBLOCKS:CG.NBLOCKS;
        for(int i=0;i<n;i++)
            for(int k=0;k<arr[i].nrec;k++){
                long long r=arr[i].recs[k];
                int kind=rec_kind(r), a=rec_a(r);
                if(a<0||a>=natom||map[a]<0) continue;
                /* M3-3c：重打包必须带走原记录的 type_src，否则标记退化成 NONE（层 1 会拒） */
                if(kind==REC_KIND_LABEL||kind==REC_KIND_SYM)
                    arr[i].recs[k]=rec_pack_ts(kind,map[a],rec_b(r),rec_c(r),rec_tsrc(r));
                else if(kind>=REC_KIND_INS){
                    int ix=kind-REC_KIND_INS;
                    if(ITAB[ix].n&&((ITAB[ix].fmt==3&&!strcmp(ITAB[ix].n,"JAL"))
                                    ||(ITAB[ix].fmt==2&&!rec_is_store(ITAB[ix].n))))
                        arr[i].recs[k]=rec_pack_ts(kind,map[a],rec_b(r),rec_c(r),rec_tsrc(r));
                }
            }
    }
    free(map);
    hir_verify_stage(NULL,HIR_S1_ORD,&HIRV_DG_RELBL);   /* A14 接线 / A15 阶段 S1b：_start 块已封、FBLOCKS 仍有货 */
}
/* 窥孔优化：基本块内 ADDI 复制链传播 ============
 * ADDI rd, rs, 0 是寄存器复制。在基本块内维护 canonical[rd]=rs，
 * 把后续对 rd 的源引用替换为 rs，消除冗余 MOVE。
 * 遇到 label / 跳转 / 非复制指令即清空对应链（保守，保证语义）。
 */
static int parse_mov(const char*line,int*rd,int*rs){
    while(*line==' '||*line=='\t')line++;
    if(strncmp(line,"ADDI",4)||!isspace((unsigned char)line[4])) return 0;
    line+=4; while(*line==' '||*line=='\t')line++;
    char a[32]={0},b[32]={0},c[32]={0};
    char*dst[3]={a,b,c}; int k=0;
    while(*line&&k<3){
        const char*q=line; while(*q&&*q!=',')q++;
        int L=q-line; if(L>=32)L=31; memcpy(dst[k],line,L); dst[k][L]=0; k++;
        char*t=dst[k-1]; while(*t==' '||*t=='\t')t++; memmove(dst[k-1],t,strlen(t)+1);
        if(!*q)break; line=q+1;
    }
    if(k<3) return 0;
    if(strcmp(c,"0")&&strcmp(c,"zero")) return 0;
    int d=find_reg(a),s=find_reg(b);
    if(d<0||s<0||d==s) return 0;
    *rd=d;*rs=s; return 1;
}
static void peephole(void){
    /* M3-02 B1：记录<->文本桥。窥孔默认关闭；保留原算法逐行语义：
     * 物化全部记录为文本，跑原 copy-prop 链，再重新记录化。 */
    int nin=CG.NREC;
    char **IN=malloc(sizeof(char*)*(size_t)(nin?nin:1));
    if(!IN) return;
    for(int i=0;i<nin;i++){
        char b[2048];
        rec_text(rec_getv(i),b,sizeof(b));
        IN[i]=strdup(b);
    }
    char **NEW=malloc(sizeof(char*)*(size_t)(nin?nin:1));
    if(!NEW){ for(int i=0;i<nin;i++) free(IN[i]); free(IN); return; }
    int NNEW=0;
    int canon[32]; for(int i=0;i<32;i++)canon[i]=-1;
    for(int i=0;i<nin;i++){
        char*line=IN[i];
        char*s=line; while(*s==' '||*s=='\t')s++;
        if(*s=='_'||*s=='.'||strchr(s,':')){ for(int k=0;k<32;k++)canon[k]=-1; NEW[NNEW++]=strdup(line); continue; }
        char op[32]; sscanf(s,"%31s",op);
        if(!strcmp(op,"JAL")||!strcmp(op,"JALR")||!strcmp(op,"BEQ")||!strcmp(op,"BNE")||
           !strcmp(op,"ECALL")||!strcmp(op,"BLT")||!strcmp(op,"BGE")){
            for(int k=0;k<32;k++)canon[k]=-1; NEW[NNEW++]=strdup(line); continue;
        }
        int rd,rs;
        if(parse_mov(line,&rd,&rs)){
            int src = (canon[rs]>=0)?canon[rs]:rs;
            if(src==rd){ continue; }
            char nl[128]; snprintf(nl,sizeof(nl),"ADDI %s, %s, 0",regname(rd),regname(src));
            NEW[NNEW++]=strdup(nl);
            canon[rd]=src;
        } else {
            int wr=-1;
            char a[32]; if(sscanf(s,"%31s %31s",op,a)>=2){ wr=find_reg(a); }
            if(wr>=0) canon[wr]=-1;
            NEW[NNEW++]=strdup(line);
        }
    }
    rec_reset();
    for(int i=0;i<NNEW;i++) rec_from_line(NEW[i]);
    for(int i=0;i<nin;i++) free(IN[i]);
    for(int i=0;i<NNEW;i++) free(NEW[i]);
    free(IN); free(NEW);
    /* A14：peephole 走「记录→文本→记录」重建，收尾时 RECF 已被 rec_reset 释放、块表也已拼接掉，
     * 对象回到 S0-OPEN（记录在 slab 流里、无块）。此处校验的是重建后的记录流，不是原 RECF。 */
    hir_verify_stage(NULL,HIR_S0_OPEN,&HIRV_DG_PEEP);
}

/* 两遍汇编 */
/* ---- 符号地址装载展开（2026-11-22 §5.7，链接器首案核心） ----
 * LINE 里的 `&name` 地址引用（数据全局/函数）由 assemble_all 在汇编期展开为
 * load_imm128 等价的分段装载序列（1~N 条）。两遍（计数/编码）走同一生成器，
 * 标签下标保持一致。动机：数据地址（如 qs_tmp_wide@2511）超出 ADDI 的 IMM7
 * （±1093），且烘焙 gen 期常量会被跨单元重排/peephole 弄错位——符号化 +
 * 汇编期展开一次解决。 */
/* ---- L15 W4.1 细块视图：prog 指令槽表（汇编与 TRV2 发射共用）--------------------------------
 * 计数轮定出槽数后整块 calloc(progcap) 是一次 2.4M 请求，放不进降低点之后最大只剩 246,510 的空闲洞
 * （W4.1 RFC 实测）→ 顶高 brk 2,399,382。改成固定块长 3^6 = 729 槽（6,561 tryte）逐块 calloc：
 * 每块落得进碎洞；块数上限 3^6 = 729（531,441 槽），超限硬报错。取槽只经 PGW(i)（下标实参不得带
 * 副作用——宏里求值两次）；pg_alloc 失败时返回实际槽数 < cap，由调用方诚实停机。 */
#define PG_SLOTS 729
#define PG_MAXC 729
static uint32_t*PG_BLK[PG_MAXC];
static int PG_N;
#define PGW(i) (PG_BLK[(unsigned)(i)/PG_SLOTS][(unsigned)(i)%PG_SLOTS])
static int pg_alloc(int cap){                 /* 增量分配块表，返回累计容量（槽数）；失败返回已分配容量 */
    int need=(cap+PG_SLOTS-1)/PG_SLOTS; int c;
    if(need>PG_MAXC) return 0;
    for(c=PG_N;c<need;c++){
        PG_BLK[c]=calloc((size_t)PG_SLOTS,sizeof(uint32_t));
        if(!PG_BLK[c]) return PG_N*PG_SLOTS;
        PG_N=c+1;
    }
    return PG_N*PG_SLOTS;
}
static void pg_zero(void){                    /* 复用：全部块清零（与整块 memset 等价） */
    int c;
    for(c=0;c<PG_N;c++) memset(PG_BLK[c],0,(size_t)PG_SLOTS*sizeof(uint32_t));
}
static void pg_putn(int idx,const uint32_t*w,int used){ int k; for(k=0;k<used;k++) PGW(idx+k)=w[k]; }
static int sym_emit_seg(uint32_t*prog,int idx,int rd,long long n){
    if(n<0){ idx=sym_emit_seg(prog,idx,rd,-n);
             if(prog) prog[idx]=encR(O_OP,1,rd,0,0,rd);   /* SUB rd, zero, rd */
             return idx+1; }
    long long h=n/2187, lo=n%2187; const long long HALF7=(2187-1)/2;
    if(lo>HALF7){ lo-=2187; h++; }
    if(h==0){ if(prog) prog[idx]=encI(O_OPIMM,(int)lo,0,0,rd); return idx+1; }
    if(prog) prog[idx]=encU(O_LUI,(int)h,rd); idx++;              /* LUI rd, h */
    if(lo){ if(prog) prog[idx]=encI(O_OPIMM,(int)lo,rd,0,rd); idx++; }  /* ADDI rd, rd, lo */
    return idx;
}
static int sym_emit(uint32_t*prog,int idx,int rd,long long v){
    if(v==0){ if(prog) prog[idx]=encI(O_OPIMM,0,0,0,rd); return idx+1; }
    const long long B=3486784401LL; const long long HALFB=(B-1)/2;
    long long segs[8]; int ns=0; long long m=v;
    while(m){ long long seg=m%B; m/=B; if(seg>HALFB){seg-=B;m++;} segs[ns++]=seg; }
    idx=sym_emit_seg(prog,idx,rd,segs[ns-1]);
    for(int i=ns-2;i>=0;i--){
        if(prog) prog[idx]=encI(O_OPIMM,20,rd,4,rd); idx++;       /* SLLI rd, rd, 20 */
        idx=sym_emit_seg(prog,idx,SCRATCH,segs[i]);
        if(prog) prog[idx]=encR(O_OP,0,SCRATCH,rd,0,rd); idx++;   /* ADD rd, rd, tp */
    }
    return idx;
}
/* 从汇编行解析 &sym 的值与目的寄存器（操作数一）；成功返回 0。
 * is_lbl=1 表示值来自函数标签（TRV2 发射需随流重排重写）——
 * 全局数据地址不受流打包影响，标记 0。 */
static int sym_parse_lbl(const char*line,char*sym,int symcap,long long*val,int*rd,int*is_lbl);
static int sym_parse(const char*line,char*sym,int symcap,long long*val,int*rd){
    int dummy; return sym_parse_lbl(line,sym,symcap,val,rd,&dummy);
}
static int sym_parse_lbl(const char*line,char*sym,int symcap,long long*val,int*rd,int*is_lbl){
    *is_lbl=0;
    const char*amp=strchr(line,'&'); if(!amp) return -1;
    snprintf(sym,symcap,"%s",amp+1);
    char*e2=sym; while(*e2&&!isspace((unsigned char)*e2)&&*e2!=',')e2++; *e2=0;
    int la=find_label(sym);
    if(la<0 && !ASM.RELAX_MODE) la=prev_label(sym);   /* 计数期前向引用：上一轮布局 */
    if(la>=0){ *val=(long long)la*4; *is_lbl=1; }
    else if(!strncmp(sym,"__strocc_",9)||!strncmp(sym,"__strimp_",9)||!strncmp(sym,"__str_",6)
            ||!strncmp(sym,"__strh_",7)){
        /* 字符串符号（2026-11-22 §5.7 字符串符号化）：__str_<k>（主单元）/
           __strimp_<j>（导入单元，经改名映射）/ __strocc_<o>（M3-04-β 函数体
           occurrence，经 OCC_K 映射到最终 k）/ __strh_<k>（X1-T0b HIR 模块串，
           模块内下标 + HIR_STR_BASE）——k/j = STRSEG 下标，
           地址 = STRSEG_START + 前缀和 STRLEN[0..k-1] */
        int k=-1;
        if(!strncmp(sym,"__strocc_",9)){
            int o=atoi(sym+9);
            if(o<0||o>=CG.NOCC||CG.OCC_K[o]<0) return -1;
            k=CG.OCC_K[o];
        }
        else if(!strncmp(sym,"__strimp_",9)) k=atoi(sym+9);
        else if(!strncmp(sym,"__strh_",7)) k=HIR_STR_BASE+atoi(sym+7);
        else k=atoi(sym+6);
        if(k<0||k>CG.NSTR) return -1;
        long long a=CG.STRSEG_START;
        for(int t=0;t<k&&t<CG.NSTR;t++) a+=CG.STRLEN[t];
        *val=a;
    }
    else { Global*gd=global_find(sym); if(!gd) return -1; *val=gd->addr; }
    {   /* 目的寄存器 = 助记符后的第一个操作数 */
        char op[32]; if(sscanf(line,"%31s",op)!=1) return -1;
        const char*p=line+strlen(op); while(*p==' '||*p=='\t')p++;
        char rn[32]; int k=0;
        while(*p&&*p!=','&&*p!=' '&&*p!='\t'&&k<31) rn[k++]=*p++;
        rn[k]=0;
        *rd=find_reg(rn);
    }
    return *rd>=0?0:-1;
}

/* DEF-RELAX-01：文本行的槽位记法。计数轮与判定轮共用这一份（各写一遍，汇编文本上的 strchr 清点
 * 就翻倍）。返回这一行占的槽数：
 *   带标签的行  → 先记标签（add=1 时；判定轮的标签已由计数轮登记，不重复），冒号后的指令占 1 槽
 *   &符号 行    → 解析得展开条数；未命中（首轮前向引用）按保守上界 7 槽
 *   普通指令行  → -1，由调用方编码并按弛豫标记占槽 */
static int asm_txt_count(const char*s,int idx,int add){
    if(*s&&strchr(s,':')){ char*colon=strchr(s,':'); *colon=0; if(add) add_label(s,idx); *colon=':';
        char*t=colon+1; while(*t==' ')t++; return *t?1:0; }
    else if(*s&&strchr(s,'&')){
        char sym[128]; long long v; int rd;
        if(sym_parse(s,sym,sizeof(sym),&v,&rd))
            return 7;                     /* 未命中（首轮前向引用）：保守上界 */
        return sym_emit(NULL,idx,rd,v)-idx; /* 仅计数 */
    }
    return -1;
}


/* M3-02 B2a：记录级编码——汇编侧不再把指令行还原成文本再逐行解析。
 * RAW/RAW_SYM/SYM 行仍走文本路径（rec_text + asm_line/sym_parse_lbl）；
 * 指令记录直接按字段编码。ASM.CURASM 仍用 rec_text 生成，保持诊断原文。 */
static int rec_label_slot(int atomid,int allow_prev){
    const char*n=atom_name(atomid);
    int lt=find_label(n);
        if(lt<0&&allow_prev&&ASM.RELAX_MODE) lt=prev_label(n);
        if(lt<0&&!ASM.RELAX_MODE) lt=prev_label(n);   /* ARCH-TRAMPO：veneer 判距需要上一轮布局（前向引用） */
        if(lt<0&&ASM.ASM_FINAL) asm_undef(n);
    return lt;
}
static uint32_t rec_encode(long long r,int idx){
    int kind=rec_kind(r);
    int ix=kind-REC_KIND_INS;
    const InstDef*d=&ITAB[ix];
    int a=rec_a(r), b=rec_b(r), c=rec_c(r);
    int b0=b%243,b1=b/243,c0=c%243;
    int imm=a-REC_BIAS;
    { char lb[512]; rec_text(r,lb,sizeof lb); snprintf(ASM.CURASM,sizeof ASM.CURASM,"%s",lb); }
    if(!strcmp(d->n,"ECALL")) return encI(O_SYSTEM,0,0,0,0);
    if(!strcmp(d->n,"FENCE.I")) return encI(O_FENCE,1,0,0,0);
    if(d->fmt==0){
        if(!strcmp(d->n,"TNOT")) return encR(O_TLOGIC,2,0,b1,0,b0);
        return encR(d->op,d->f2,c0,b1,d->fu,b0);
    }
    if(d->fmt==1){
        if(rec_is_load(d->n)){
            if(tc_compact()&&!strcmp(d->n,"LW")&&b1==TC_FP&&tc_reg(b0)>=0
               &&imm>=-IMM7_LIM&&imm<=IMM7_LIM)
                return enc_tc(1,tc_reg(b0),imm);
            return encI(d->op,imm,b1,d->fu,b0);
        }
        if(tc_compact()&&!strcmp(d->n,"ADDI")&&tc_reg(b0)>=0&&tc_reg(b1)>=0
           &&imm>=-40&&imm<=40)
            return enc_tc_addi(tc_reg(b0),tc_reg(b1),imm);
        return encI(d->op,imm,b1,d->fu,b0);
    }
    if(d->fmt==2){
        if(rec_is_store(d->n)){
            if(tc_compact()&&!strcmp(d->n,"SW")&&b1==TC_FP&&tc_reg(b0)>=0
               &&imm>=-IMM7_LIM&&imm<=IMM7_LIM)
                return enc_tc(2,tc_reg(b0),imm);
            return encS(d->op,imm,b0,b1,d->fu);
        }
        /* B3-2：FSW 是访存（rs2=freg 源、rs1=整数地址），但不在 rec_is_store 名单，
         * 若落到下方 branch 路径会把 rs2/rs1 串反、立即数当分支偏移丢掉——静默错编。
         * opcode=20 的 S 型访存档（funct 2/3）按 S 编码，字段同 SW：rec_bpack(fs,base)。 */
        if(d->op==20){
            return encS(d->op,imm,b0,b1,d->fu);
        }
        int rp=rlx_find(ASM.RELAX_CUR);
        int lt=rec_label_slot(a,1);
        int bimm=(lt>=0)?(lt-idx):0;
        int lim=br_window_slots();
        /* DEF-RELAX-01：已标记的分支不再判距。形态固定为反条件短跳（imm=2）+ 编码轮的 JAL，
         * 目标槽每次取当前标签表——窗内的已标记分支照样正确（与距离无关）。此前窗内的已标记
         * 分支要么走 TC 压缩再跟一条陈旧目标的 JAL（短跳成立、不成立也跳），要么 JAL 指向
         * 标记那一刻的旧位置。 */
        if(rp>=0){
            if(lt>=0) ASM.RLX_LV[rp]=lt;
            int rev=(d->fu%2)?d->fu-1:d->fu+1;
            return encS(d->op,2,b1,b0,rev);
        }
        if(tc_compact()&&b1==0&&lt>=0&&tc_reg(b0)>=0&&bimm>=-lim&&bimm<=lim)
            return enc_tc(!strcmp(d->n,"BEQ")?3:4,tc_reg(b0),bimm);
        if(lt>=0&&(bimm>lim||bimm<-lim)){
            if(rlx_mark(ASM.RELAX_CUR,lt)) ASM.RELAX_HIT=1;
            int rev=(d->fu%2)?d->fu-1:d->fu+1;
            return encS(d->op,ASM.RELAX_MODE?2:bimm,b1,b0,rev);
        }
        return encS(d->op,bimm,b1,b0,d->fu);
    }
    if(!strcmp(d->n,"JAL")){
        int lt=rec_label_slot(a,0);
        if(lt<0&&ASM.RELAX_MODE) lt=prev_label(atom_name(a));   /* ARCH-TRAMPO：计数轮前向引用用上一轮布局（否则首轮永远看不到越窗） */
        int jimm=(lt>=0)?(lt-idx):0;
        int rp=rlx_find(ASM.RELAX_CUR);
        if(rp>=0){                                               /* DEF-RELAX-01：已标记的 veneer，目标槽同样每次刷新 */
            if(lt>=0) ASM.RLX_LV[rp]=lt;
            if(!ASM.RELAX_MODE) return encU(O_JAL,jimm,b0);
            return encU(O_JAL,199290,b0);
        }
        if(tc_compact()&&lt>=0&&(b0==ZERO||b0==RA)&&jimm>=-2460&&jimm<=2460)
            return enc_tc_jump(b0==RA?1:0,jimm);
        /* ARCH-TRAMPO：JAL 越窗 → veneer-in-place。判据用槽距保守窗
         * IMM13_LIM/4：TRV2 密度 3~4 tryte/槽，4×199290=796160 ≤ 797161
         * 确定装得下；199291 起可能越窗 → 必跳板（可能越就跳，绝不漏）。
         * TRV1 槽制 imm13 就是槽距，同一窗同样保守。TC 近调用（±2460）
         * 已在上面先行，远距必不满足 TC 窗，互不干扰。 */
        if(lt>=0&&ASM.OUT_FMT_TRV2&&(jimm>TRV_TRAMPO_SLOTWIN||jimm<-TRV_TRAMPO_SLOTWIN)){
            if(rlx_mark2(ASM.RELAX_CUR,lt,1)) ASM.RELAX_HIT=1; /* veneer 标记；布局将变 → 外层再迭代 */
            if(!ASM.RELAX_MODE) return encU(O_JAL,jimm,b0);   /* 编码轮：占位词被 veneer 覆盖 */
            return encU(O_JAL,199290,b0);                     /* 计数轮占位（值无意义） */
        }
        return encU(O_JAL,jimm,b0);
    }
    return encU(d->op,imm,b0);                /* LUI */
}

/* ARCH-TRAMPO：veneer 展开槽固定 5（sym_emit 绝对地址最坏 4 槽 + JALR 1 槽）。
 * 编码轮遇 TRV_TRAMPO 标记行：sym_emit 装目标绝对地址到 t3（SYM 段登记，
 * write_trv2 既有循环随流重写），随后 JALR rd, 0(t3)。rd 沿用原 JAL rd：
 * JALR ra 链接=下一条，与原 JAL ra 返回地址逐位一致；JALR zero 纯跳。
 * t3(=28) 是 caller-clobbered 临时，调用点活跃临时在 JAL 前已压 CSAVE，
 * veneer 执行窗口内无人持有跨 JAL 存活的 t3 值。 */
#define TRV_TRAMPO_SLOTS 5

/* DEF-RELAX-01：判距对象 = 条件分支 + JAL（其余指令的编码与标签无关）。 */
static int rec_is_jump(const InstDef*d){
    return !strcmp(d->n,"JAL")||(d->fmt==2&&d->op!=20&&!rec_is_store(d->n));
}
/* DEF-RELAX-01：判定轮。汇编的定点分两层——计数轮只数布局（标签位置、&符号 展开、已标记行的
 * 槽数），数到布局不再变（labels_settled）才走这一遍：只对跳转行判越窗、打标记，目标取本轮
 * LABS、位置取本轮计数，同一份坐标。有新标记 → 布局要变 → 外层回计数轮重新定点。
 *
 * 此前的做法是计数轮里边数边判，拿「上一轮标签坐标 − 本轮指令坐标」判距：前向 &符号 首轮
 * 按 7 槽预占、次轮展开回缩，跟在后面的前向分支被整批误标为越窗；而按当前标签表已解析的
 * 向后分支又不标。已标记的行还只在再次越窗时刷新目标槽——窗内的永不刷新，最终编码出
 * 「反条件短跳 + JAL 陈旧槽」：目标落在程序外是 TRV2: JAL 越界（错拒），落在程序内是
 * 静默错跳。
 * idx 的记法与计数轮逐行相同，坐标 = 进入本轮时定点的那份布局：本轮新打的标记不占槽（布局
 * 还没按它重数）。若让新标记当场占槽，遍历到后半程序时 idx 已比标签表多出几百槽——向后分支
 * 被判长、向前分支被判短（自编译实测：第 1 波 508 个标记里有 342 条向后分支属误标）。 */
static void rlx_decide_pass(void){
    int idx=0;
    for(int i=0;i<CG.NREC;i++){
        long long rec=rec_getv(i);
        int kd=rec_kind(rec);
        if(kd==REC_KIND_EMPTY) continue;
        if(kd==REC_KIND_LABEL) continue;
        if(kd>=REC_KIND_INS){
            int was=rlx_find(i);               /* 进入本轮前就有的标记 */
            if(rec_is_jump(&ITAB[kd-REC_KIND_INS])){
                ASM.RELAX_CUR=i; ASM.RELAX_MODE=1;
                rec_encode(rec,idx);
                ASM.RELAX_MODE=0;
            }
            idx += (was>=0&&ASM.RLX_TRAMPO[was]) ? TRV_TRAMPO_SLOTS : 1 + (was>=0);
            continue;
        }
        char line[512]; rec_text(rec,line,sizeof(line));
        char*s=line; while(*s==' '||*s=='\t')s++;
        int n=asm_txt_count(s,idx,0);
        if(n>=0){ idx+=n; continue; }      /* 带标签 / &符号 行：记法同计数轮 */
        int was=rlx_find(i);
        ASM.RELAX_CUR=i; ASM.RELAX_MODE=1;
        asm_line(s,idx);
        ASM.RELAX_MODE=0;
        idx += 1 + (was>=0);
    }
}
/* ===================== B3-3a 浮点字面量 TF45 编码地基 =====================
 * binary64 位模式 → TF45 45-trit raw 的精确编码（round-to-nearest）。
 * 与 tinycc/tri-gen.c 的 tri_tf45_bin64_exact 同构、与 float/float.py 的
 * FloatFormat.encode 逐位对拍。全程整数运算（32-bit limb bignum），无 double/frexp/
 * log/pow——这是**自举硬约束**：cc.c 会被 trirv_cc 自身编译（std_lock），
 * 源码里一旦出现浮点字面量或浮点算术就触发 float_guard，自举即红。
 *
 * 为何输入是 binary64 位模式而非十进制文本：tri-gen 权威路径是 strtod → binary64 →
 * 编码。十进制精确值 1/10 与 binary64 近似 0.1（0x3FB999999999999A）编码差 1 ulp
 * （原型实测 0x…2A1 vs 权威 0x…2A2）。字面量文本先经宿主 strtod 得 binary64 位模式，
 * 再喂本函数——这一步在调用方（B3-3b 接词法层时）完成，本批只锁编码算法本身。
 *
 * 当前调用面只有 tf45_selftest 白盒探针（TRV_TF45ENC_SELFTEST）；不碰词法层
 * float_guard（解拦截属 D4/U1），不进 eval_bin（算术发射属 B3-3b）。调用面封闭。 */
#define TRV_BN_LIMBS 80
/* 二进制幂用乘法构造——位运算锁（E）禁止 << >> | & ^：三值 guest 上语义不同。
 * 本段只在 host 自检调用，但锁按词法全扫源码，故一律乘除模拟。 */
static uint64_t trv_pow2u(int n){ uint64_t r=1; while(n-->0) r*=2; return r; }
static tri_uw trv_pow2w(int n){ tri_uw r=1; while(n-->0) r*=2; return r; } /* 宽域 2^n（n=64 不回绕） */
typedef struct { uint32_t w[TRV_BN_LIMBS]; int n; } TriBn;
static void trv_bn_zero(TriBn *a){ memset(a,0,sizeof *a); }
static void trv_bn_trim(TriBn *a){ while(a->n>0&&a->w[a->n-1]==0) a->n--; }
static void trv_bn_from_u64(TriBn *a,uint64_t v){
    trv_bn_zero(a); a->w[0]=(uint32_t)(v%4294967296ULL); a->w[1]=(uint32_t)(v/4294967296ULL); a->n=2; trv_bn_trim(a);
}
static void trv_bn_copy(TriBn *d,const TriBn *s){ memcpy(d,s,sizeof *d); }
static int trv_bn_cmp(const TriBn *a,const TriBn *b){
    int i; if(a->n!=b->n) return a->n<b->n?-1:1;
    for(i=a->n-1;i>=0;i--) if(a->w[i]!=b->w[i]) return a->w[i]<b->w[i]?-1:1;
    return 0;
}
static void trv_bn_shl(TriBn *a,int bits){
    int words,i; if(bits<=0||a->n==0) return;
    words=bits/32; bits%=32;
    if(words){
        for(i=TRV_BN_LIMBS-1;i>=0;i--) a->w[i]=(i>=words)?a->w[i-words]:0;
        a->n+=words; if(a->n>TRV_BN_LIMBS) a->n=TRV_BN_LIMBS;
    }
    if(bits){
        uint32_t carry=0;
        for(i=0;i<a->n;i++){
            uint64_t wide=(uint64_t)a->w[i]*trv_pow2u(bits)+carry; /* 模拟 (w<<bits)|carry */
            carry=(uint32_t)(a->w[i]/trv_pow2u(32-bits));         /* 模拟 w>>(32-bits) */
            a->w[i]=(uint32_t)(wide%4294967296ULL);
        }
        if(carry&&a->n<TRV_BN_LIMBS) a->w[a->n++]=carry;
    }
    trv_bn_trim(a);
}
static void trv_bn_mul3(TriBn *a){
    uint64_t carry=0; int i;
    for(i=0;i<a->n;i++){ uint64_t x=(uint64_t)a->w[i]*3+carry; a->w[i]=(uint32_t)(x%4294967296ULL); carry=x/4294967296ULL; }
    if(carry&&a->n<TRV_BN_LIMBS) a->w[a->n++]=(uint32_t)carry;
}
static void trv_bn_mul3n(TriBn *a,int n){ while(n-->0) trv_bn_mul3(a); }
static void trv_bn_sub(TriBn *a,const TriBn *b){
    int64_t borrow=0; int i;
    for(i=0;i<a->n;i++){
        int64_t x=(int64_t)a->w[i]-(i<b->n?b->w[i]:0)-borrow;
        borrow=x<0; a->w[i]=(uint32_t)(x+borrow*4294967296LL);
    }
    trv_bn_trim(a);
}
static int trv_bn_bitlen(const TriBn *a){
    uint32_t top; int b=0; if(a->n==0) return 0;
    top=a->w[a->n-1]; while(top){b++;top/=2;} return (a->n-1)*32+b;
}
static int trv_bn_bit(const TriBn *a,int i){
    if(i<0||i/32>=a->n) return 0; return (int)((a->w[i/32]/trv_pow2u(i%32))%2);
}
/* 正 N/D 四舍五入（半上），商预期 ≤ 3^34，返回 uint64。 */
static uint64_t trv_bn_div_round(const TriBn *N,const TriBn *D){
    TriBn rem,tmp; uint64_t q=0; int i,bl=trv_bn_bitlen(N);
    trv_bn_zero(&rem);
    for(i=bl-1;i>=0;i--){
        trv_bn_shl(&rem,1);
        if(trv_bn_bit(N,i)){ rem.w[0]+=1; if(rem.n==0) rem.n=1; }
        trv_bn_trim(&rem);
        if(trv_bn_cmp(&rem,D)>=0){ trv_bn_sub(&rem,D); if(i<64) q+=trv_pow2u(i); }
    }
    trv_bn_copy(&tmp,&rem); trv_bn_shl(&tmp,1);
    if(trv_bn_cmp(&tmp,D)>=0) q++;
    return q;
}
/* v=m×2^e2（m>0）与 3^k 比较：返回 trv_bn_cmp 口径。 */
static int trv_bin64_cmp_pow3(uint64_t m,int e2,long k){
    TriBn N,D,L,R;
    trv_bn_from_u64(&N,m); trv_bn_from_u64(&D,1);
    if(e2>=0) trv_bn_shl(&N,e2); else trv_bn_shl(&D,-e2);
    trv_bn_copy(&L,&N); trv_bn_copy(&R,&D);
    if(k>=0) trv_bn_mul3n(&R,(int)k); else trv_bn_mul3n(&L,(int)-k);
    return trv_bn_cmp(&L,&R);
}
/* TF45 档位常量：bias / max_exp（float/float.py TF45）；3^34/3^44 由 trv_tf_p3 乘出 */
#define TRV_TF_BIAS_W   29524L
#define TRV_TF_MAXEXP_W 59049L                  /* 3^10-1 */
static tri_uw trv_tf_p3(int n){ tri_uw r=1; while(n-->0) r*=3; return r; } /* n≥0 */
/* binary64 位模式 → TF45 raw（tri_uw 45-trit 字，实测 <3^45）。与权威逐位一致。
 * 入参是位模式，函数体内无浮点、无位运算——自举双锁（H+E）安全。
 * 位的拆解全部用除/取模：sign=u/2^63，exp=(u/2^52)%2^11，frac=u%2^52，隐式位=+2^52。 */
static tri_uw trv_tf45_enc_bits(uint64_t u){
    uint64_t frac,m; int sign,exp,e2; long e3,k,E; tri_uw M,PM,PS,INF;
    sign=(int)(u/9223372036854775808ULL);                  /* 2^63 */
    exp=(int)((u/4503599627370496ULL)%2048);               /* (u/2^52) mod 2^11 */
    frac=u%4503599627370496ULL;                            /* u mod 2^52 */
    PM=trv_tf_p3(34); PS=trv_tf_p3(44); INF=(tri_uw)TRV_TF_MAXEXP_W*PM;
    if(exp==2047) return frac?(PS+INF+1):(sign?PS+INF:INF);       /* NaN / ±Inf */
    if(exp==0){m=frac;e2=-1074;} else {m=frac+4503599627370496ULL;e2=exp-1075;} /* 隐式位 2^52 */
    if(!m) return sign?PS:0;                                       /* ±0 */
    {   int bl=0; uint64_t t=m; while(t){bl++;t/=2;}
        e3=(long)((bl-1+e2)*6309/10000);                            /* log3 粗估 */
        while(trv_bin64_cmp_pow3(m,e2,e3)<0) e3--;                   /* 精确修正下界 */
        while(trv_bin64_cmp_pow3(m,e2,e3+1)>=0) e3++;
    }
    k=33-e3;
    {   TriBn N,D; uint64_t mm;
        trv_bn_from_u64(&N,m); trv_bn_from_u64(&D,1);
        if(e2>=0) trv_bn_shl(&N,e2); else trv_bn_shl(&D,-e2);
        if(k>=0) trv_bn_mul3n(&N,(int)k); else trv_bn_mul3n(&D,(int)-k);
        mm=trv_bn_div_round(&N,&D);
        M=(tri_uw)mm;
        if(M>=PM){ M/=3; e3++; }
    }
    E=e3+TRV_TF_BIAS_W;
    if(E>=TRV_TF_MAXEXP_W) return sign?PS+INF:INF;                   /* 上溢 */
    if(E<=0) return sign?PS:0;                                        /* 下溢 */
    return (sign?PS:0)+(tri_uw)E*PM+M;
}

/* B3-3a 编码自检（TRV_TF45ENC_SELFTEST=1，只报不写产物、main 早期返回）：
 * 期望 raw 由 float/float.py 的 TF45.encode 离线逐位生成并固化（高低 64 位），
 * 覆盖 ±0/±1/常见十进制小数/大整数/π/e 等。证明 trv_tf45_enc_bits 与权威 oracle
 * 逐位一致；不依赖本函数自证（期望值来自独立 Python 模块）。 */
static int tf45_selftest(void){
    static const struct { uint64_t bits; uint64_t hi,lo; const char*nm; } C[]={
        {0x0000000000000000ULL,0x00ULL,0x0000000000000000ULL,"0.0"},
        {0x8000000000000000ULL,0x35ULL,0x62710dff03187271ULL,"-0.0"},
        {0x3ff0000000000000ULL,0x1aULL,0xb12ea707ae5edb77ULL,"1.0"},
        {0xbff0000000000000ULL,0x50ULL,0x139fb506b1774de8ULL,"-1.0"},
        {0x3ff8000000000000ULL,0x1aULL,0xb13886ff818c3939ULL,"1.5"},
        {0xbff8000000000000ULL,0x50ULL,0x13a994fe84a4abaaULL,"-1.5"},
        {0x4004000000000000ULL,0x1aULL,0xb14c46ef27e6f4bcULL,"2.5"},
        {0x3fe0000000000000ULL,0x1aULL,0xb0fd47308e7c06b0ULL,"0.5"},
        {0x3fb999999999999aULL,0x1aULL,0xb09e7ab23cc882a2ULL,"0.1"},
        {0x400921fb54442d18ULL,0x1aULL,0xb16ad5775939ca10ULL,"pi"},
        {0x4005bf0a8b145769ULL,0x1aULL,0xb150968d9d9aade6ULL,"e"},
        {0x4024000000000000ULL,0x1aULL,0xb1a7586adfdeaab4ULL,"10"},
        {0x4059000000000000ULL,0x1aULL,0xb220483952a1f784ULL,"100"},
        {0x40f86a0000000000ULL,0x1aULL,0xb38cd77337d98a2eULL,"1e5"},
        {0x3ee4f8b588e368f1ULL,0x1aULL,0xaeb225a4046b0762ULL,"1e-5"},
        {0x405edd2f1a9fbe77ULL,0x1aULL,0xb2260052ba0020ecULL,"123.456"},
        {0x401c000000000000ULL,0x1aULL,0xb1843c1629e80804ULL,"7"},
        {0x4022000000000000ULL,0x1aULL,0xb1a526a5947f4089ULL,"9"},
        {0x403b000000000000ULL,0x1aULL,0xb1e06674878f7312ULL,"27"},
        {0x3fe8000000000000ULL,0x1aULL,0xb10c17244b401352ULL,"0.75"},
        {0x4202a05f20000000ULL,0x1aULL,0xb5f4878b8600fea8ULL,"1e10"},
        {0x3ddb7cdfd9d7bdbbULL,0x1aULL,0xac5353ce2978e73dULL,"1e-10"}
    };
    int bad=0,k,n=(int)(sizeof C/sizeof C[0]);
    for(k=0;k<n;k++){
        tri_uw got=trv_tf45_enc_bits(C[k].bits);
        tri_uw want=(tri_uw)C[k].hi*trv_pow2w(64)+(tri_uw)C[k].lo;   /* hi×2^64 + lo */
        if(got!=want){
            fprintf(stderr,"TF45ENC %s: got 0x%llx%016llx want 0x%llx%016llx\n",C[k].nm,
                    (unsigned long long)(got/trv_pow2w(64)),(unsigned long long)got,
                    C[k].hi,(unsigned long long)C[k].lo);
            bad++;
        }
    }
    fprintf(stderr,"TF45ENC_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* ===== B4.5-0′（DEF-FPARSE-01）：浮点字面量 = 精确十进制→TF45 内核（与 guest strtod 同一份源码）=====
 * U1-1 的解析器是一份手写走位：uint64 累加器 + 80 limb 的 TriBn——第 20 位有效数字回绕、10^772 起装不下
 * （1e800 静默错编、1e20000 让编译器挂死）、尾数进位方向写反（值成 1/9）、没有值域检查、遇 C23 数字
 * 分隔符即停（1'000.5 编成 1.0）。2026-12-13 用户裁决升级为架构级重写：
 *   cc/declit.c 是唯一实现（七层；线性小商除法；尾部精确细化，没有位数上限；显式值域与指数检查），
 *   本文件与 libc-musl/musl/strtod.c 各自 #include 它——host/guest 同构。
 *   纪律见 docs/hard-gates.md G-FLOAT-PARSE，锁见 tests/cc_fparse_edge.py。
 * 这里只剩薄封装：内核给 (hi, lo) 两个 64 位半部，拼成 45-trit 字。 */
#include "declit.c"
static tri_uw trv_dec_to_tf45(const char *s,int len){
    TrvDlOut out;
    trv_fparse_err=trv_declit(s,len,1,&out);       /* 字面量文本允许数字分隔符 ' */
    return (tri_uw)out.hi*trv_pow2w(64)+(tri_uw)out.lo;
}
/* B4.5-0′：字面量转换出内部错——响亮失败。正常输入到不了；到了就是内核缺陷，不得静默。 */
static void fparse_diag(int line,const char *lit,int len){
    cx_errorf("L%d: error: floating constant '%.*s' cannot be converted to TF45"
              " (trirv_declit internal error %d)\n",line,len,lit,trv_fparse_err);
}

/* TRV_FPARSE_SELFTEST=1：十进制文本经 trv_dec_to_tf45 与精确判据 tests/_tf45_dec.py 的固化期望
 * 逐位对拍，拆 hi×2^64+lo。前 15 组是 U1-1 的常规形态；B4.5-0′ 追加进位 / 20 位 / 分隔符 / 大指数 /
 * 值域两端 / 百位数字，以及尾部精确细化（超过 1000 位有效数字）与符号的现场构造用例。 */
static int tfparse_selftest(void){
    static const struct { const char*s; uint64_t hi,lo; } C[]={
        {"1.5",26ULL,12770105175357274425ULL},
        {"0.5",26ULL,12753427993657607856ULL},
        {"1.0",26ULL,12767325645073996663ULL},
        {"1.",26ULL,12767325645073996663ULL},
        {"2.5",26ULL,12775664235923829948ULL},
        {"0.1",26ULL,12726744502938141345ULL},
        {"1e5",26ULL,12937952719386806830ULL},
        {"1.5e-3",26ULL,12667782327038970190ULL},
        {"3.141592653589793",26ULL,12784265200819358224ULL},
        {"100.0",26ULL,12835338349042595716ULL},
        {"0.75",26ULL,12757597289082524498ULL},
        {"1e-5",26ULL,12588165294832944993ULL},
        {"1e10",26ULL,13111253448500772520ULL},
        {"123.456",26ULL,12836948143174066412ULL},
        {"0.0",0ULL,0ULL},
        {"16677181699666568.6",26ULL,13334349822862660009ULL},     /* 3^34-0.4：进位到 3^34 */
        {"98765432109876543210.0",26ULL,13460584445580735344ULL},  /* 20 位有效数字 */
        {"1'000.5",26ULL,12869459084989170048ULL},                 /* 数字分隔符 */
        {"1e800",28ULL,3831531380263985179ULL},                    /* 旧容量装不下 */
        {"1e14087",53ULL,7076789095305330664ULL},                  /* 上溢 → +Inf */
        {"1e-14087",0ULL,0ULL},                                    /* 下溢 → +0 */
        {"-0.0",53ULL,7093466277004997233ULL},                     /* 负零：符号 trit */
        {"3.1415926535897932384626433832795028841971693993751058209749445923078164062862089986280348253421170679",
         26ULL,12784265200819358224ULL}                            /* π 的 100 位 = π 的 16 位 */
    };
    int bad=0,k,n=(int)(sizeof C/sizeof C[0]);
    for(k=0;k<n;k++){
        tri_uw want=(tri_uw)C[k].hi*trv_pow2w(64)+(tri_uw)C[k].lo;
        tri_uw got=trv_dec_to_tf45(C[k].s,(int)strlen(C[k].s));
        if(got!=want){
            bad++; fprintf(stderr,"FPARSE %s: got %llu:%llu want %llu:%llu\n",C[k].s,
                (unsigned long long)(got/trv_pow2w(64)),(unsigned long long)got,
                (unsigned long long)(want/trv_pow2w(64)),(unsigned long long)want);
        }
    }
    {   /* B4.5-0′：尾部精确细化——前 1000 位进大数，其余逐位比对（期望 = 同值的短写法） */
        static char big[1600];
        tri_uw one,want_up,want_dn; int i;
        one=trv_dec_to_tf45("1.0",3); want_up=trv_dec_to_tf45("16677181699666568.6",19); want_dn=trv_dec_to_tf45("16677181699666568.4",19);
        for(i=0;i<1520;i++) big[i]='0';
        big[0]='1'; big[1]='.'; big[1502]='1'; big[1503]=0;      /* 1.000…0001（1502 位有效数字）→ 舍到 1.0 */
        if(trv_dec_to_tf45(big,1503)!=one||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 1.000…0001\n"); }
        for(i=0;i<1520;i++) big[i]='0';
        memcpy(big,"16677181699666568.5",19); big[1519]=0;          /* 平局 + 1500 个 0：平局即升 */
        if(trv_dec_to_tf45(big,1519)!=want_up||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 平局+零\n"); }
        big[1518]='1';                                             /* 平局 + ε：升 */
        if(trv_dec_to_tf45(big,1519)!=want_up||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 平局+ε\n"); }
        memcpy(big,"16677181699666568.4",19);                       /* 中点 − ε：不升 */
        for(i=19;i<1519;i++) big[i]='9';
        if(trv_dec_to_tf45(big,1519)!=want_dn||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 中点−ε\n"); }
        n+=4;
    }
    fprintf(stderr,"FPARSE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* B3-1 机器码自检（TRV_FCODE_SELFTEST=1，只报不写产物、main 早期返回）：
 * 证明 emit_frr → rec → rec_encode 这条链产出的 F 算术机器码与权威 ISA
 * （isa/isa.py 的 enc_R/INST；期望值由该模块离线逐位生成后固化于此）一致。
 * 期望表覆盖四条算术 opcode 与边界寄存器号（0/31/中间值）；
 * 另测越界编号与非 F opcode 必须被拒且不产出记录——「越界静默编出」比报错危险。 */
static int fcode_selftest(void){
    static const struct { const char*op; int fd,fs1,fs2; uint32_t want; } C[]={
        {"FADD",0,0,0,129140182u},
        {"FADD",31,31,31,179175205u},
        {"FADD",5,28,30,177521131u},
        {"FSUB",0,31,17,156856033u},
        {"FMUL",15,7,23,165952171u},
        {"FDIV",31,0,15,153062425u}
    };
    int n=0,bad=0;
    for(unsigned k=0;k<sizeof(C)/sizeof(C[0]);k++){
        int before=CG.NREC, rc=emit_frr(C[k].op,C[k].fd,C[k].fs1,C[k].fs2);
        n++;
        if(rc!=0||CG.NREC!=before+1){
            bad++; fprintf(stderr,"FCODE_SELFTEST %s f%d,f%d,f%d 发射失败(rc=%d,nrec+%d)\n",
                           C[k].op,C[k].fd,C[k].fs1,C[k].fs2,rc,CG.NREC-before);
            continue;
        }
        uint32_t w=rec_encode(rec_getv(before),before);
        n++;
        if(w!=C[k].want){
            bad++; fprintf(stderr,"FCODE_SELFTEST %s f%d,f%d,f%d 编码 %u 应为 %u\n",
                           C[k].op,C[k].fd,C[k].fs1,C[k].fs2,w,C[k].want);
        }
    }
    { /* 越界：freg 只有 f0..f31；越界/非 F opcode 必须返回 -1 且不产出记录 */
        const int badv[][3]={{32,0,0},{-1,0,0},{0,32,0},{0,0,-1},{0,0,32}};
        for(unsigned k=0;k<sizeof(badv)/sizeof(badv[0]);k++){
            int before=CG.NREC;
            int rc=emit_frr("FADD",badv[k][0],badv[k][1],badv[k][2]);
            n++;
            if(rc!=-1||CG.NREC!=before){
                bad++; fprintf(stderr,"FCODE_SELFTEST 越界 (%d,%d,%d) 未被拒(rc=%d,nrec+%d)\n",
                               badv[k][0],badv[k][1],badv[k][2],rc,CG.NREC-before);
            }
        }
        int before=CG.NREC;
        int rc=emit_frr("ADD",1,2,3);
        n++;
        if(rc!=-1||CG.NREC!=before){
            bad++; fprintf(stderr,"FCODE_SELFTEST 非 F opcode ADD 未被拒(rc=%d,nrec+%d)\n",
                           rc,CG.NREC-before);
        }
    }
    fprintf(stderr,"FCODE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* B3-2 机器码 + 编号空间自检（TRV_FMEM_SELFTEST=1，只报不写产物、main 早期返回）：
 * 证明 emit_flw/emit_fsw → rec → rec_encode 产出的 F 访存机器码与权威 ISA
 * （isa/isa.py:encode 离线逐位生成的固化期望值）一致。重点钉住两点：
 *   ① FLW 的 rd=freg / rs1=整数地址寄存器混合编号（rec_bpack(fd,base)）；
 *   ② FSW 的 S 型访存编码——它不在 rec_is_store 名单，rec_encode 为其单独走
 *      opcode=20 的 S 型分支；若退化到 branch 路径会串 rs2/rs1 且丢立即数。
 * 另测 fd/fs/base 越界必须 return -1 且不产出记录（「越界静默编出」比报错危险）。 */
static int fmem_selftest(void){
    static const struct { const char*op; int fd,base,imm; uint32_t want; } C[]={
        {"FLW",0,8,0,159671u},
        {"FLW",31,2,100,159474710u},
        {"FLW",15,5,-40,3423112508u},
        {"FLW.S",0,8,0,157484u},
        {"FSW",0,8,0,164045u},
        {"FSW",31,2,100,178610636u},
        {"FSW",15,5,-40,3381665186u},
        {"FSW.S",0,8,0,161858u}
    };
    int n=0,bad=0;
    for(unsigned k=0;k<sizeof(C)/sizeof(C[0]);k++){
        int isld=!strncmp(C[k].op,"FLW",3);
        int before=CG.NREC;
        int rc=isld?emit_flw(C[k].op,C[k].fd,C[k].base,C[k].imm)
                   :emit_fsw(C[k].op,C[k].fd,C[k].base,C[k].imm);
        n++;
        if(rc!=0||CG.NREC!=before+1){
            bad++; fprintf(stderr,"FMEM_SELFTEST %s f%d,(%d) imm%d 发射失败(rc=%d,nrec+%d)\n",
                           C[k].op,C[k].fd,C[k].base,C[k].imm,rc,CG.NREC-before);
            continue;
        }
        uint32_t w=rec_encode(rec_getv(before),before);
        n++;
        if(w!=C[k].want){
            bad++; fprintf(stderr,"FMEM_SELFTEST %s f%d,(%d) imm%d 编码 %u 应为 %u\n",
                           C[k].op,C[k].fd,C[k].base,C[k].imm,w,C[k].want);
        }
    }
    { /* 越界：freg 编号 0..31、整数地址寄存器 0..31；越界必须返回 -1 且不产出记录 */
        const int badv[][2]={{32,0},{-1,0},{0,32},{0,-1},{32,32}};
        for(unsigned k=0;k<sizeof(badv)/sizeof(badv[0]);k++){
            int before=CG.NREC;
            int rc=emit_flw("FLW",badv[k][0],badv[k][1],0);
            n++;
            if(rc!=-1||CG.NREC!=before){
                bad++; fprintf(stderr,"FMEM_SELFTEST FLW 越界 (%d,%d) 未被拒(rc=%d,nrec+%d)\n",
                               badv[k][0],badv[k][1],rc,CG.NREC-before); }
            before=CG.NREC;
            rc=emit_fsw("FSW",badv[k][0],badv[k][1],0);
            n++;
            if(rc!=-1||CG.NREC!=before){
                bad++; fprintf(stderr,"FMEM_SELFTEST FSW 越界 (%d,%d) 未被拒(rc=%d,nrec+%d)\n",
                               badv[k][0],badv[k][1],rc,CG.NREC-before); }
        }
    }
    fprintf(stderr,"FMEM_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* B3-3b（解封批次2·F 后端第三原子笔续）：freg 值域设施地基。
 * 字面描述（值域切换接 eval + eval_bin 算术发射 + FCVT 对拍）经开工前验真不可整段照做：
 * 词法层字面量接入与 eval_bin 生产调用都要解 float_guard 才有端到端判据（属 D4/U1），
 * 越出本笔。本笔只落可原子验收的值域设施：混合编号判定 + 8 槽 freg 分配器 +
 * 算术/搬运/转换三类发射包装，调用面封闭只在白盒自检。
 *
 * 混合编号空间：整数寄存器物理号 0..31（REGTAB/TPOOL 零改动）；freg 虚拟号
 * 64..95 = 64 + 物理 freg 0..31。这样"整数 5 号寄存器"与"f5"不再同号同形——
 * 同为 int 5 与 69，混用即刻被 fidx 判据拒绝，不靠注释纪律。物理号只在发射
 * 包装内部由 trv_fidx() 换算，绝不出值域层。8 槽口径同 tri-gen 的浮点槽位。 */
static int trv_is_fval(int v){ return v>=TRV_FVAL_BASE && v<TRV_FVAL_BASE+32; }
static int trv_fidx(int v){ return trv_is_fval(v)? v-TRV_FVAL_BASE : -1; }
static int trv_fval(int i){ return (i>=0&&i<32)? TRV_FVAL_BASE+i : -1; }
static int facq(void){ if(CG.FDN>=TRV_FVAL_CAP) return -1; return trv_fval(CG.FDN++); }
static void frel(void){ if(CG.FDN>0) CG.FDN--; }
static int fin_fp(int v){ int i=trv_fidx(v); return i>=0 && i<CG.FDN; }

/* 值域严格发射包装：freg 参数必须是 fval 虚拟号，整数号混入一律 return -1 且不产记录。
 * FCVT 本身也是混合编号：FCVT.W/.W.T 的 rd 是整数、rs1 是 freg；FCVT.F 反之；
 * 方向由 ITAB funct（5/8=f2i，7=i2f）判定，逆方向即拒。 */
static int emit_farith_v(const char*op,int fd,int fs1,int fs2){
    int d=trv_fidx(fd),a=trv_fidx(fs1),b=trv_fidx(fs2);
    if(d<0||a<0||b<0) return -1;
    return emit_frr(op,d,a,b);
}
static int emit_flw_v(const char*op,int fd,int base,int imm){
    int d=trv_fidx(fd);
    if(d<0||base<0||base>31) return -1;
    return emit_flw(op,d,base,imm);
}
static int emit_fsw_v(const char*op,int fs,int base,int imm){
    int s=trv_fidx(fs);
    if(s<0||base<0||base>31) return -1;
    return emit_fsw(op,s,base,imm);
}
/* B4-a：F 比较专用值域包装。与 emit_farith_v 的关键差异（B3-3b「格式相同≠字段
 * 语义相同」同型陷阱）：算术 fd/fs1/fs2 全是 freg；比较的 **rd 是整数寄存器**
 * （结果 0/1 落整数域），fs1/fs2 才是 freg。emit_frr 硬编码 op==19 不能复用，
 * 此处按 ITAB 条目直接 rec_pack（与 emit_fcvt_v 同构）。op 白名单 FEQ/FLT/FLE
 * （op=21 且 f2=1 的 TF45 档，排除 .S 档 f2=0）；rd 整数 0..31、fs 必须 fval
 * 虚拟号（trv_fidx 换算），混入整数号一律 return -1 且不产记录。 */
static int emit_fcmp_v(const char*op,int rd,int fs1,int fs2){
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=0||d->op!=21||d->f2!=1) return -1;
    if(strcmp(op,"FEQ")&&strcmp(op,"FLT")&&strcmp(op,"FLE")) return -1;
    if(rd<0||rd>31) return -1;
    int a=trv_fidx(fs1),b=trv_fidx(fs2);
    if(a<0||b<0) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(rd,a),rec_cpack(b,0,0),TY_SRC_NA));
    return 0;
}
static int emit_fcvt_v(const char*op,int rd,int rs1){
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=0||d->op!=20) return -1;
    int f2i=(d->fu==5||d->fu==8);
    if(!f2i&&d->fu!=7) return -1;
    int fd,fs;
    if(f2i){ fs=trv_fidx(rs1); if(fs<0||rd<0||rd>31) return -1; fd=rd; }
    else   { fd=trv_fidx(rd);  if(fd<0||rs1<0||rs1>31) return -1; fs=rs1; }
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(fd,fs),rec_cpack(0,0,0),TY_SRC_NA));
    return 0;
}

/* U3：整数寄存器 v 与 TF45 raw 的双向转换，结果落 TPOOL[d0]（维持求值不变量）。
 * 浮点值的运行时载体始终是整数寄存器里的 TF45 raw，freg 只在指令瞬间借用：
 *   to_float=1 (i2f)：v 是普通整数 → FCVT.F(rd=freg, rs1=v) → FSW → LW 回 TPOOL[d0]（raw）
 *   to_float=0 (f2i)：v 是 TF45 raw → FLW 进 freg → FCVT.W.T(rd=整数, rs1=freg) → TPOOL[d0]（整数，向零截断）
 * 方向由 emit_fcvt_v 按 ITAB funct 硬校验；逆方向传入即 return -1。 */
static int emit_fcvt_raw(int v,int to_float,int d0){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F conversion without raw-move slot\n"); exit(2); }
    int d=CG.TPOOL[d0];
    int ff=facq();
    if(ff<0){ fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F conversion > %d)\n",TRV_FVAL_CAP); exit(2); }
    int so=CG.FSPILL_OFF + (ff-TRV_FVAL_BASE)*9;
    if(to_float){
        /* i2f：整数 v → FCVT.F → freg；再 FSW/LW 回整数寄存器（TF45 raw） */
        if(emit_fcvt_v("FCVT.F", ff, v)!=0){ fprintf(stderr,"internal: FCVT.F emit failed\n"); exit(2); }
        if(emit_fsw_v("FSW", ff, 8, so)!=0){ fprintf(stderr,"internal: FSW i2f failed\n"); exit(2); }
        if(d!=v) emit_ri("ADDI", d, v, 0);   /* 先让 d 有 v 值兜底（下面覆盖） */
        load_off(d, 8, so, slot_int_t());
    } else {
        /* f2i：raw v → FLW 进 freg → FCVT.W.T → 整数寄存器 d */
        store_off(v, 8, so, slot_int_t());
        if(emit_flw_v("FLW", ff, 8, so)!=0){ fprintf(stderr,"internal: FLW f2i failed\n"); exit(2); }
        if(emit_fcvt_v("FCVT.W.T", d, ff)!=0){ fprintf(stderr,"internal: FCVT.W.T emit failed\n"); exit(2); }
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI", CG.TPOOL[d0], d, 0); d=CG.TPOOL[d0]; }
    }
    frel();
    CG.TDN=d0+1;
    return d;
}

/* B4-c：TF45 精确取负 = 翻转符号 trit。raw = s*3^44 + rest（rest < 3^44），
 * 故 raw<P_SIGN → +P_SIGN，否则 -P_SIGN。整数 SUB(0,raw) / -raw 都不对：
 * FSUB(0,a) 把 +0 变 +0，得不到 -0。P_SIGN 常量用编译期乘法链避免 ULL 溢出。 */
#define TF45_PSIGN ((tri_wide)1*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3)
static int emit_fneg_raw(int v,int d0){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F neg without raw-move slot\n"); exit(2); }
    int t=tacq();                         /* TPOOL[d0]：P_SIGN 常量槽 */
    load_imm128(t, TF45_PSIGN);
    int d=tacq();                         /* TPOOL[d0+1]：结果槽（不得与 t 同槽——
                                           * load_imm128 多段装载会覆写 t 自身，实测） */
    char*neg=newlbl("fnegn"),*end=newlbl("fnege");
    emit_branch("BGEU", v, t, neg);      /* s=1：raw>=P_SIGN，减符号权重 */
    emit_rr("ADD", d, v, t);             /* s=0：加符号权重 */
    emit_jal(ZERO,end);
    lbl(neg); emit_rr("SUB", d, v, t);
    lbl(end); CG.TDN=d0+2; return d;
}

/* ---- B4.5-a（DEF-FLOAT-STATIC-INIT-01）：静态初值的浮点常量求值 ----
 * 此前 init_encode 没有浮点概念：纯 N_NUM 把 TF45 raw 当整数原样写（正字面量碰巧对）；
 * 一元负按整数取负再编码（`double g=-3.0;` 得 0、`double g=-1e-14131;` 丢负号）；
 * 整数字面量给浮点目标不换算（`double g=3;` 得 0）；其余经 s_static 的整数算术把 raw 当整数
 * 运算（`double g=1.0-4.0;` 得垃圾、`int g=(int)3.9;` 得 raw 当整数）。运行期路径
 * （gen_init_at → emit_fcvt_raw → VM 的 FCVT）一直是对的，只有静态存储期这一条路错。
 *
 * 两条换算与 float/float.h 的运行期实现逐位同算法——tf_from_i128 / tf_to_i128_trunc：
 * 全程只用乘 / 除 / 取模 / 加减 / 比较，中间值不越 3^34 与 45-trit 有符号范围，宿主 __int128
 * 与 guest 45-trit long 同结果。三列互证见 tests/cc_fstatic_init.py 的 C 段
 * （静态初值 = 运行期同值 = 十进制判据）。
 *   范围外：浮点 → 整数的有限值越出 45-trit 有符号范围时，C 是未定义行为，运行期给的是回绕值
 *   （实测 `int x=(int)1e22;` 得 1137061880347498661358）；编译期不复现垃圾，响亮拒绝。
 *   Inf / NaN → 0，与运行期一致。
 *   _Bool ← 浮点按 C 语义：值 ≠ 0 即 1（±Inf 也是 1）。运行期今天是「截断后非零」
 *   （`(_Bool)0.5` 得 0，DEF-F2BOOL-CAST-01），那一半归 B4.5-c。
 * 折叠不了的——浮点算术 / 比较 / 调用，以及含浮点字面量的整数算术组合（`3*(int)2.0`）——
 * 同样响亮拒绝，不再静默出值；完整的编译期浮点折叠归 N-M4-1。
 * 一元负 = 翻转符号 trit（同 emit_fneg_raw）：整数取负不适用于 ±0，得不到 −0。 */
#define FSI_WHY_NC    "不是常量表达式"
#define FSI_WHY_FOLD  "浮点常量表达式无法在编译期折叠——编译期浮点算术 / 比较折叠归 N-M4-1"
#define FSI_WHY_RANGE "浮点常量转整数超出 45-trit 有符号范围（C 未定义行为；运行期得到的是回绕值）"

/* 浮点字面量节点：词法层在 s 上挂 TRV_FLT_MARK，numw 是 TF45 raw */
static int is_flit(Node*n){ return n&&n->k==N_NUM&&n->s&&!strcmp(n->s,TRV_FLT_MARK); }
/* 子树里有没有浮点字面量：整数目标的初值据此决定走不走换算 */
static int fnum_in(Node*n){
    if(!n) return 0;
    if(is_flit(n)) return 1;
    return fnum_in(n->e)||fnum_in(n->l)||fnum_in(n->r)||fnum_in(n->cond)||fnum_in(n->then)||fnum_in(n->els);
}
/* 整数 → TF45 raw（同 tf_from_i128）。e = 使 x ≥ 3^e 的最大值；e ≤ 33 时尾数 M = x·3^(33−e)
 * 精确，否则 M = x / 3^(e−33)，2r ≥ 除数进位（最近舍入、半升）；M 到 3^34 则 M/3、e 加一
 * （x = 3^(e+1)−1 会进上来）。零带符号。 */
static tri_wide tf_raw_from_int(tri_wide a){
    tri_wide x=a<0?-a:a, p=1, m3=1, d3=1, M, r, P34=s_pow3(34);
    int e=0, i;
    if(!x) return a<0?TF45_PSIGN:0;
    while(x>=p*3){ p*=3; e++; }
    if(e<=33){ for(i=e;i<33;i++) m3*=3; M=x*m3; }
    else { for(i=33;i<e;i++) d3*=3; M=x/d3; r=x%d3; if(2*r>=d3) M+=1; }
    if(M>=P34){ M/=3; e+=1; }
    return (a<0?TF45_PSIGN:0)+(tri_wide)(e+TRV_TF_BIAS_W)*P34+M;
}
/* TF45 raw → 向零截断的整数（同 tf_to_i128_trunc）。阶码 59048 是 ±Inf / NaN，得 0。
 * 小数点左侧有 e3 位就把尾数乘 3 e3 次；每次乘之前先判会不会越出 45-trit 有符号范围——
 * 越了是 C 的未定义行为，*ok=0 交给调用方响亮拒绝。e3 < 0 且 −e3 ≥ 34 时商必为 0。 */
static tri_wide tf_int_from_raw(tri_wide raw,int*ok){
    tri_wide neg=raw>=TF45_PSIGN, r=neg?raw-TF45_PSIGN:raw, P34=s_pow3(34);
    tri_wide E=r/P34, M=r-E*P34, x, d3, lim=s_half()/3;
    long e3; int i;
    *ok=1;
    if(E>=TRV_TF_MAXEXP_W-1) return 0;
    if(E==0&&M==0) return 0;
    e3=(long)E-TRV_TF_BIAS_W-33;
    if(e3>=0){ x=M; for(i=0;i<e3;i++){ if(x>lim){ *ok=0; return 0; } x*=3; } }
    else { if(-e3>=34) return 0; d3=1; for(i=0;i<-e3;i++) d3*=3; x=M/d3; }
    return neg?-x:x;
}
/* 值 = TF45 raw。接受：浮点字面量、一元 ±、浮点类型之间的 cast、三目（条件是整数常量）、
 * 任意整数常量表达式（先折成整数再换算）。
 * 三目按结构取选中的一臂再换算，不看这个节点自己的类型：expr_type_calc 没有 N_IF 分支，
 * 条件表达式现在一律落默认的 int（两臂都是浮点也是；DEF-COND-TYPE-01，另批修）。 */
static int s_fval(Node*n,tri_wide*out,const char**why){
    Type*et=expr_type_adt(n);
    if(n->k==N_IF){ tri_wide c; if(!s_ival(n->cond,NULL,&c,why)) return 0; return s_fval(c?n->then:n->els,out,why); }
    if(!(et&&type_is_float_t(et))){              /* 整数类型的表达式 → 整数 → TF45 */
        if(!s_ival(n,NULL,out,why)) return 0;
        *out=tf_raw_from_int(*out); return 1;
    }
    if(is_flit(n)){ *out=n->numw; return 1; }
    if(n->k==N_UN&&n->s&&n->e){
        if(!strcmp(n->s,"+")) return s_fval(n->e,out,why);
        if(!strcmp(n->s,"-")){
            if(!s_fval(n->e,out,why)) return 0;
            *out=(*out<TF45_PSIGN)?*out+TF45_PSIGN:*out-TF45_PSIGN; return 1;
        }
    }
    if(n->k==N_CAST&&n->e) return s_fval(n->e,out,why);
    *why=FSI_WHY_FOLD; return 0;
}
/* 值 = 整数。子树里没有浮点字面量的直接交给 s_static；有的只接受「求值会经过浮点」的那几种：
 * 浮点 → 整数（就在这里换算；目标 tgt 是 _Bool 时按 C 语义判非零）、一元 + - !、三目、cast。
 * 其余（含浮点字面量的整数算术组合等）折叠不了。sizeof 的操作数不求值，照旧走 s_static。 */
static int s_ival(Node*n,Type*tgt,tri_wide*out,const char**why){
    Type*et=expr_type_adt(n);
    SVal sv;
    if(!fnum_in(n)){
        if(!s_static(n,&sv)||sv.sym){ *why=FSI_WHY_NC; return 0; }
        *out=sv.v; return 1;
    }
    if(et&&type_is_float_t(et)){
        tri_wide rv; int inr=1;
        if(!s_fval(n,&rv,why)) return 0;
        if(tgt&&(type_kind(tgt)==TY_BOOL||type_kind(tgt)==TY_TBOOL)){
            *out=!(rv==0||rv==TF45_PSIGN); return 1;
        }
        *out=tf_int_from_raw(rv,&inr);
        if(!inr){ *why=FSI_WHY_RANGE; return 0; }
        return 1;
    }
    switch(n->k){
    case N_SIZEOF:                                   /* 操作数不求值：里面的浮点字面量不算数 */
        if(!s_static(n,&sv)||sv.sym){ *why=FSI_WHY_NC; return 0; }
        *out=sv.v; return 1;
    case N_UN:
        if(!n->s||!n->e) break;
        if(!strcmp(n->s,"+")) return s_ival(n->e,tgt,out,why);
        if(!strcmp(n->s,"-")){ if(!s_ival(n->e,tgt,out,why)) return 0; *out=-*out; return 1; }
        if(!strcmp(n->s,"!")){ if(!s_ival(n->e,NULL,out,why)) return 0; *out=(*out==0); return 1; }
        break;
    case N_IF:
        if(!s_ival(n->cond,NULL,out,why)) return 0;
        { int c=(*out!=0); return s_ival(c?n->then:n->els,tgt,out,why); }
    case N_CAST:
        {   Type*ct=expr_type_adt(n);
            if(!ct||ty_has_ptr(ct)) break;
            if(!s_ival(n->e,ct,out,why)) return 0;
            *out=s_cast_narrow(ct,0,*out); return 1; }
    default: break;
    }
    *why=FSI_WHY_FOLD; return 0;
}

/* B4-d：浮点 ++/-- 的 ±1.0 步长。整数路径 inc_step_add 的 ADDI 1 对 TF45 raw
 * 是错编（raw(1.0)=492382671561522338679 ≠ 1）——旧值经 FLW 进 freg，FADD/FSUB
 * 步长后 FSW 写回，旧值/新值都落整数寄存器。dec=1 时步长取负（FSUB 用正步长
 * 等价）。返回新值所在寄存器（CG.TPOOL[d0]）。 */
static int emit_fincdec(int oldv,int d0,int dec){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F incdec without raw-move slot\n"); exit(2); }
    int fa=facq(), fb=facq();
    if(fa<0||fb<0){ fprintf(stderr,"UNSUPPORTED: freg pool exhausted\n"); exit(2); }
    int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*9;
    store_off(oldv, 8, so, slot_int_t());
    if(emit_flw_v("FLW", fa, 8, so)!=0) exit(2);
    int one=tacq(); load_imm128(one, (tri_wide)1);
    if(emit_fcvt_v("FCVT.F", fb, one)!=0) exit(2);       /* fb = raw(1.0) */
    if(dec){                                             /* B4-d: -- 走 FSUB 正步长 */
        if(emit_farith_v("FSUB", fa, fa, fb)!=0) exit(2);
    } else {
        if(emit_farith_v("FADD", fa, fa, fb)!=0) exit(2);
    }
    if(emit_fsw_v("FSW", fa, 8, so)!=0) exit(2);
    int d=CG.TPOOL[d0];
    load_off(d, 8, so, slot_int_t());
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}

/* B4-c：裸浮点真值 bool(a) = (a != +0.0)。+0.0 由 FCVT.F(ZERO) 直接产出
 *（比 B4-b 原拟双 FLW 少一次搬运），FEQ 结果取反得真值——-0.0 正确为假
 *（TF45 raw=0 唯一对应 +0.0、raw=P_SIGN 唯一对应 -0.0，FEQ 走 VM tf_cmp
 * 真 TF45 语义）。ARCH-TRAMPO 跳板已兜底 imm13，不再做整数 SLTU 收缩。
 * 关系比较不走这里，仍走 B4-a 的 emit_fcmp_v。 */
static int emit_ftruth(int v,int d0){
    /* B4-c: 浮点真值转换（FEQ(a,+0.0) 取反） */
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F truth without raw-move slot\n"); exit(2); }
    int fa=facq(), fz=facq();
    if(fa<0||fz<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F truth > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*9;          /* fa/fz 先后共用同一搬运槽 */
    store_off(v, 8, so, slot_int_t());
    if(emit_flw_v("FLW", fa, 8, so)!=0){ fprintf(stderr,"internal: FLW truth a failed\n"); exit(2); }
    if(emit_fcvt_v("FCVT.F", fz, ZERO)!=0){ fprintf(stderr,"internal: FCVT.F truth zero failed\n"); exit(2); }
    int d=CG.TPOOL[d0];
    if(emit_fcmp_v("FEQ", d, fa, fz)!=0){ fprintf(stderr,"internal: F truth FEQ emit failed\n"); exit(2); }
    emit_ri("SLTIU", d, d, 1);                             /* a==+0.0 → 1 取反成 a!=+0.0 */
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}

/* B3-3b 白盒自检（TRV_FVAL_SELFTEST=1，只报不写产物、main 早期返回）：
 * 逐位对拍 isa.encode 固化期望值（算术/搬运/转换三类各取边界寄存器号），
 * 钉住 fval 虚拟号→物理号的换算；越界与整数号混入必须 return -1 且不产记录；
 * 分配器 8 槽边界与"释放后可复用"亦测。调用面封闭，不碰 eval/eval_bin/lex/fsem。 */
static int fval_selftest(void){
    static const struct { const char*op; int fd,fs1,fs2; uint32_t want; } A[]={
        {"FADD",64,65,66,132348511u},{"FSUB",71,95,79,153667576u},
        {"FMUL",95,64,71,140305654u},{"FDIV",79,72,88,167568364u}
    };
    static const struct { const char*op; int fd,base,imm; uint32_t want; } M[]={
        {"FLW",64,5,0,100622u},{"FLW",95,27,100,159966785u},
        {"FSW",79,10,-40,3381763601u},{"FSW",64,31,0,616754u}
    };
    static const struct { const char*op; int rd,rs1; uint32_t want; } V[]={
        {"FCVT.W",5,67,70139u},{"FCVT.W.T",10,84,411446u},{"FCVT.F",71,13,271397u}
    };
    /* B4-a：F 比较固化组（edge 寄存器号：rd=0/5/31 整数，fs1/fs2=fval 64..95）。
     * want 与 isa.encode(FEQ/FLT/FLE, rd, 物理freg, 物理freg) 逐位对拍。 */
    static const struct { const char*op; int rd,fs1,fs2; uint32_t want; } C[]={
        {"FEQ",0,64,65,130734507u},{"FLT",5,95,64,129752679u},{"FLE",31,72,88,167566611u}
    };
    int n=0,bad=0;
    { /* 编号判定边界 */
        struct { int v,w; } B[]={{63,-1},{64,0},{95,31},{96,-1},{-1,-1}};
        for(unsigned k=0;k<sizeof(B)/sizeof(B[0]);k++){
            n++; if(trv_fidx(B[k].v)!=B[k].w){ bad++;
                fprintf(stderr,"FVAL_SELFTEST fidx(%d)=%d want %d\n",B[k].v,trv_fidx(B[k].v),B[k].w); }
        }
        n++; if(trv_fval(0)!=64||trv_fval(31)!=95||trv_fval(32)!=-1||trv_fval(-1)!=-1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST trv_fval 边界错\n"); }
    }
    for(unsigned k=0;k<sizeof(A)/sizeof(A[0]);k++){
        int before=CG.NREC;
        int rc=emit_farith_v(A[k].op,A[k].fd,A[k].fs1,A[k].fs2);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",A[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=A[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",A[k].op,w,A[k].want); }
    }
    for(unsigned k=0;k<sizeof(M)/sizeof(M[0]);k++){
        int ld=!strncmp(M[k].op,"FLW",3), before=CG.NREC;
        int rc=ld?emit_flw_v(M[k].op,M[k].fd,M[k].base,M[k].imm)
                 :emit_fsw_v(M[k].op,M[k].fd,M[k].base,M[k].imm);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",M[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=M[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",M[k].op,w,M[k].want); }
    }
    for(unsigned k=0;k<sizeof(V)/sizeof(V[0]);k++){
        int before=CG.NREC;
        int rc=emit_fcvt_v(V[k].op,V[k].rd,V[k].rs1);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",V[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=V[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",V[k].op,w,V[k].want); }
    }
    for(unsigned k=0;k<sizeof(C)/sizeof(C[0]);k++){
        int before=CG.NREC;
        int rc=emit_fcmp_v(C[k].op,C[k].rd,C[k].fs1,C[k].fs2);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",C[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=C[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",C[k].op,w,C[k].want); }
    }
    { /* 整数号混入 freg 槽、fval 混入整数槽、越界、非 F opcode：全拒且不产记录 */
        struct { const char*op; int a,b,c; } X[]={
            {"FADD",5,65,66},{"FADD",64,5,66},{"FADD",64,65,5},
            {"FLW",5,5,0},{"FLW",64,63,0},{"FSW",5,5,0},{"FSW",64,-1,0},
            {"FCVT.W",67,3,0},{"FCVT.F",7,67,0},{"ADD",64,65,66},{"FCVT.W",64,3,0}
        };
        for(unsigned k=0;k<sizeof(X)/sizeof(X[0]);k++){
            int before=CG.NREC,rc;
            if(!strcmp(X[k].op,"FADD")||!strcmp(X[k].op,"ADD"))
                rc=emit_farith_v(X[k].op,X[k].a,X[k].b,X[k].c);
            else if(!strcmp(X[k].op,"FLW")) rc=emit_flw_v(X[k].op,X[k].a,X[k].b,X[k].c);
            else if(!strcmp(X[k].op,"FSW")) rc=emit_fsw_v(X[k].op,X[k].a,X[k].b,X[k].c);
            else rc=emit_fcvt_v(X[k].op,X[k].a,X[k].b);
            n++; if(rc!=-1||CG.NREC!=before){ bad++;
                fprintf(stderr,"FVAL_SELFTEST %s 混用未被拒(rc=%d,nrec+%d)\n",X[k].op,rc,CG.NREC-before); }
        }
        /* B4-a：F 比较逆例——rd 混入 fval、fs 混入整数、越界、.S 档、非比较 opcode */
        { struct { const char*op; int rd,fs1,fs2; } Y[]={
            {"FEQ",64,65,66},{"FEQ",5,5,66},{"FLT",5,65,5},
            {"FLE",32,64,65},{"FEQ.S",5,64,65},{"FADD",5,64,65}
          };
          for(unsigned k=0;k<sizeof(Y)/sizeof(Y[0]);k++){
            int before=CG.NREC;
            int rc=emit_fcmp_v(Y[k].op,Y[k].rd,Y[k].fs1,Y[k].fs2);
            n++; if(rc!=-1||CG.NREC!=before){ bad++;
                fprintf(stderr,"FVAL_SELFTEST FCMP %s 混用未被拒(rc=%d,nrec+%d)\n",Y[k].op,rc,CG.NREC-before); }
          }
        }
    }
    { /* 分配器：8 槽全满后第 9 次拒；释放后复用；fin_fp 只看已分配槽 */
        int save=CG.FDN; CG.FDN=0;
        int ok=1; for(int i=0;i<TRV_FVAL_CAP;i++){ int v=facq(); if(v!=64+i) ok=0; }
        n++; if(!ok){ bad++; fprintf(stderr,"FVAL_SELFTEST facq 序列错\n"); }
        n++; if(facq()!=-1){ bad++; fprintf(stderr,"FVAL_SELFTEST facq 满池未拒\n"); }
        n++; if(!fin_fp(64)||!fin_fp(71)||fin_fp(72)||fin_fp(5)){ bad++;
            fprintf(stderr,"FVAL_SELFTEST fin_fp 判据错\n"); }
        frel(); n++;
        if(facq()!=71){ bad++; fprintf(stderr,"FVAL_SELFTEST frel 后未复用\n"); }
        CG.FDN=save;
    }
    fprintf(stderr,"FVAL_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

static uint32_t* assemble_all(int*pn){
    /* 符号地址展开记录描述“本次汇编”的布局：跨调用累加会让 write_trv2 按
     * 旧布局的槽位回写（2026-12-04 实测：旧驱动 TRV2 路径汇编两次，长分支
     * 弛豫令两次布局错位，函数地址展开后静默错编——tests/cc_trv2_sym.py
     * 的 func/长函数×1、×2 两例在 HEAD 上 exit 20/154，期望 77）。
     * 注意：这是独立缺陷，不是自举 stage1 乱码的根因（那个是变参原型缺失，
     * 见 fn_is_variadic）。驱动现只汇编一次，此处复位是防御。 */
    LINK.NSYM=0;
    ASM.NUNDEF_LBLS=0;                  /* 每次汇编重新收集（见 ASM_FINAL） */
    /* 弛豫标记表（rlx_*）按需增长，汇编入口不再预分配 */
    /* 三阶段（2026-11-22 §5.7）：
     * 0) 定点迭代：标签收集 + &符号行展开计数。&引用可前向（如主程序引用
     *    导入单元的函数标签），首轮未命中按保守上界 7 条预占；LABS 每轮
     *    完整重建，前向引用次轮即可解析，迭代至标签位置不再变（实测 2~3 轮）。
     *    布局定点之后走判定轮给越窗的跳转打标记（DEF-RELAX-01，见 rlx_decide_pass），
     *    有新标记就回来重新数。
     * 1) 编码：LABS 已完整，&行精确展开（条数=计数轮的最终值）。
     * 外层（ADR-16，批次 3.4）：编码轮发现新的越窗 → RELAX_HIT 驱动
     * 再迭代（弛豫标记幂等，新增才算——实测 2 轮收敛）。 */
    int progcap_have=0;   /* prog 槽表现有容量（槽数）：外层再迭代时够用就复用，不重新分配 */
    /* TRV_MAP=1 keeps the legacy debug path; tests pass a per-run project-tmp filename. */
    const char*map_path=getenv("TRV_MAP");
    FILE *MAPF=map_path?fopen(!strcmp(map_path,"1")?"/tmp/map.dump":map_path,"w"):NULL;
    int encoded=0;                      /* DEF-RELAX-01：编码轮不再发现新标记才算编完 */
    for(int outer=0; outer<6; outer++){
    LINK.NSYMRAW=0;                  /* ARCH-TRAMPO：veneer 重写表每轮外层迭代重建（只有终轮 ASM_FINAL 登记） */
    int idx=0, rounds=0, settled=0;
    /* DEF-RELAX-01：两层定点。内层 = 计数轮，数到布局不再变（标签位置逐项等于上一轮——只比
     * 总槽数会漏掉总量相等的两套布局来回振荡，那种情况会拿着陈旧的标签表去编码）；布局定点
     * 之后走一遍判定轮（rlx_decide_pass），有新标记就回去重新数。到上限还没定点是硬错误：
     * 以前是带着没稳定的布局继续编码。 */
    while(!settled&&rounds<24){
        do{
        /* 上一轮标签名借用 atom 字符串（add_label 走 atom_intern），不得在此释放。 */
        /* 保存上一轮标签位置（前向引用计数用） */
        LINK.NPLAB=0;
        for(int q=0;q<LINK.NLAB;q++){
            lt_at(1,LINK.NPLAB)->name=lt_at(0,q)->name; lt_at(1,LINK.NPLAB)->idx=lt_at(0,q)->idx; LINK.NPLAB++;
        }
        lh_build(&LINK.PL_H,1,LINK.NPLAB);
        idx=0; LINK.NLAB=0; rounds++;
        lh_build(&LINK.LBL_H,0,0);
        for(int i=0;i<CG.NREC;i++){
            long long rec=rec_getv(i);
            int kd=rec_kind(rec);
            if(kd==REC_KIND_EMPTY) continue;
            if(kd==REC_KIND_LABEL){ add_label(atom_name(rec_a(rec)),idx); continue; }
            if(kd>=REC_KIND_INS){
                /* 计数轮只数槽数（DEF-RELAX-01：判越窗挪到布局定点之后的判定轮）：
                 * veneer 行占 TRV_TRAMPO_SLOTS 槽；分支弛豫行占 2 槽（ADR-16）。 */
                int rp=rlx_find(i);
                idx += (rp>=0&&ASM.RLX_TRAMPO[rp]) ? TRV_TRAMPO_SLOTS : 1 + (rp>=0);
                continue;
            }
            char line[512]; rec_text(rec,line,sizeof(line));
            char*s=line; while(*s==' '||*s=='\t')s++;
            int n=asm_txt_count(s,idx,1);
            if(n>=0) idx+=n;
            else idx += 1 + (rlx_find(i)>=0);
        }
        }while(!labels_settled()&&rounds<24);
        if(!labels_settled()) break;
        ASM.RELAX_HIT=0;
        rlx_decide_pass();                     /* 布局定点后判越窗；有新标记 → 布局要变 → 回去重数 */
        if(!ASM.RELAX_HIT) settled=1;
    }
    if(!settled){
        fprintf(stderr,"[asm] internal: 汇编定点不收敛——%d 轮计数后布局仍在变化（标签 / &符号 展开 / 弛豫标记）\n",rounds);
        exit(3);
    }
    /* 布局已定点：上一轮标签快照不再被编码轮读取（当前 LABS 与快照位置逐项相等）；
     * 归还 PL_H 分块，给 prog 细块腾出连续空洞。 */
    for(int c=0;c<LINK.PL_H.nblk;c++) free(LINK.PL_H.blk[c]);
    free(LINK.PL_H.blk);
    LINK.PL_H.blk=NULL; LINK.PL_H.nblk=0; LINK.PL_H.cap=0; LINK.NPLAB=0;
    /* 编码轮不再 atom_intern（标签名已建表、文本行只读 atom_name）；归还 atom 哈希槽表。 */
    free(CG.ATOM_H); CG.ATOM_H=NULL; CG.ATOM_CAP=0;
    *pn=idx;
    if(getenv("TRV_LABEL_DEBUG")){
        FILE*lf=fopen("/tmp/labs.dump","w");
        for(int i=0;i<LINK.NLAB;i++) fprintf(lf,"%s %d\n",lt_at(0,i)->name,lt_at(0,i)->idx);
        fclose(lf);
    }
    /* 按实际所需分配（此前按行数满量 +64，自编译 2.04 倍超额）：计数轮已定点，
     * 编码轮恰好写 idx 槽；&符号行逐条最多十几个槽，写前有越界检查兜底。
     * W5.1b-3 T3：prog 块按需增量分配；编码逐片消费记录后归还同尺寸记录 slab，
     * 让后续 PG 块直接复用（不再在 RECF 459 块 + prog 437 块同时驻留时顶高 brk）。 */
    int progcap=idx+64;
    if(progcap_have>0) pg_zero();       /* 外层重跑复用旧块：与全新 calloc 等价 */
    idx=0;
    ASM.ASM_FINAL=1;                     /* 最终编码轮：未定义标签从这里起是硬错误 */
    ASM.NBADREG=0;                       /* 最终轮重算（弛豫可能重入多轮，防同一行记两次） */
    ASM.RELAX_HIT=0;                     /* DEF-RELAX-01：外层是否再迭代只看编码轮有没有新增标记
                                            （内层定点轮打过的标记已经算进这份布局，不必因此再编一遍） */
    { int drop_s=0, drop_n=0;
    for(int i=0;i<CG.NREC;i++, rec_view_drop_step(&drop_s,&drop_n)){
        if(idx+64>progcap_have){
            int got=pg_alloc(idx+64);
            if(got<idx+64){ fprintf(stderr,"[asm] prog alloc failed idx=%d cap=%d\n",idx,progcap); exit(3); }
            progcap_have=got;
        }
        ASM.RELAX_CUR=i;
        long long rec=rec_getv(i);
        int kd=rec_kind(rec);
        if(kd==REC_KIND_EMPTY) continue;
        if(kd==REC_KIND_LABEL){
            if(MAPF) fprintf(MAPF,"%s %d\n",atom_name(rec_a(rec)),idx);
            continue;
        }
        if(kd>=REC_KIND_INS){
            int rlx=rlx_find(i);
            if(rlx>=0&&ASM.RLX_TRAMPO[rlx]){
                /* ARCH-TRAMPO：JAL veneer——
                 * 1) sym_emit 装目标绝对地址（RAW_SYM 登记 → write_trv2 随流重写）；
                 * 2) JALR rd, 0(t3) 直接编码。
                 * rec_text(JAL 行) 会在诊断里出现一次，无碍。 */
                if(idx+TRV_TRAMPO_SLOTS>progcap){ fprintf(stderr,"[asm] prog overflow veneer idx=%d cap=%d\n",idx,progcap); exit(3); }
                int e0=idx;
                {   /* DEF-RELAX-01：veneer 的目标槽与分支同样每次取当前标签表 */
                    int lt=rec_label_slot(rec_a(rec),0);
                    if(lt>=0) ASM.RLX_LV[rlx]=lt;
                }
                long long taddr=(long long)ASM.RLX_LV[rlx]*4;
                long long h=taddr/2187, lo=taddr%2187; const long long HALF7=(2187-1)/2;
                if(lo>HALF7){ lo-=2187; h++; }
                PGW(idx)=encU(O_LUI,(int)h,28); idx++;               /* LUI t3, hi */
                /* 压缩 TRV2 的实际 tryte 偏移可能改变 lo；即使 slot*4 的 lo=0，也要预留可重写槽。 */
                if(lo || (ASM.OUT_FMT_TRV2&&tc_compact())){
                    PGW(idx)=encI(O_OPIMM,(int)lo,28,0,28); idx++;  /* ADDI t3,t3,lo */
                }
                /* RAW_SYM 登记 hi 槽：write_trv2 既有循环按流偏移重编（v=off[] 新值） */
                if(LINK.NSYMRAW>=LINK.CAPSYMRAW){
                    LINK.CAPSYMRAW=LINK.CAPSYMRAW?LINK.CAPSYMRAW*2:16;
                    LINK.SYMRAW_S=realloc(LINK.SYMRAW_S,(size_t)LINK.CAPSYMRAW*sizeof(int));
                    LINK.SYMRAW_L=realloc(LINK.SYMRAW_L,(size_t)LINK.CAPSYMRAW*sizeof(int));
                    if(!LINK.SYMRAW_S||!LINK.SYMRAW_L){ fprintf(stderr,"trirv_cc: out of memory（veneer sym）\n"); exit(125); }
                }
                if(ASM.ASM_FINAL){                    /* 仅最终编码轮登记重写表（计数轮 prog=NULL 时不登记） */
                    LINK.SYMRAW_S[LINK.NSYMRAW]=e0; LINK.SYMRAW_L[LINK.NSYMRAW]=ASM.RLX_LV[rlx]; LINK.NSYMRAW++;
                }
                PGW(idx)=encI(O_JALR,0,28,0,rec_b0(rec)); idx++;     /* JALR rd, 0(t3) */
                idx=e0+TRV_TRAMPO_SLOTS;                              /* 占满 5 槽（与计数轮一致） */
            } else if(rlx>=0){
                if(idx+2>progcap){ fprintf(stderr,"[asm] prog overflow relax idx=%d cap=%d\n",idx,progcap); exit(3); }
                ASM.RELAX_MODE=1;
                PGW(idx)=rec_encode(rec,idx); ASM.RELAX_MODE=0; idx++;
                PGW(idx)=encU(O_JAL,ASM.RLX_LV[rlx]-idx,ZERO); idx++;
            } else {
                if(idx+1>progcap){ fprintf(stderr,"[asm] prog overflow idx=%d cap=%d\n",idx,progcap); exit(3); }
                PGW(idx)=rec_encode(rec,idx); idx++;
            }
            continue;
        }
        char line[512]; rec_text(rec,line,sizeof(line));
        char*s=line; while(*s==' '||*s=='\t')s++;
        if(*s&&strchr(s,':')){ char*colon=strchr(s,':'); *colon=':';
            if(MAPF){ char nm[128]; snprintf(nm,sizeof(nm),"%.*s",(int)(colon-s),s); fprintf(MAPF,"%s %d\n",nm,idx); }
            char*t=colon+1; while(*t==' ')t++; if(!*t) continue; s=t;
        }
        if(*s&&strchr(s,'&')){
            char sym[128]; long long v; int rd; int is_lbl;
            if(sym_parse_lbl(s,sym,sizeof(sym),&v,&rd,&is_lbl)){
                fprintf(stderr,"[asm] unknown symbol &%s\n",sym);
                return NULL;
            }
            /* 容量按计数轮精确分配，一行 &sym 最多展开十几个槽：写前先验，越界诚实停机 */
            if(idx+32>progcap){ fprintf(stderr,"[asm] prog overflow sym idx=%d cap=%d\n",idx,progcap); exit(3); }
            if(is_lbl){
                int e0=idx; uint32_t sb[40]; int su=sym_emit(sb,0,rd,v);     /* sym_emit 最坏 16 槽（long long 45 trit → ≤3 段） */
                if(idx+su>progcap){ fprintf(stderr,"[asm] prog overflow sym idx=%d cap=%d\n",idx+su,progcap); exit(3); }
                pg_putn(idx,sb,su); idx+=su;
                if(LINK.NSYM>=LINK.CAPSYM){LINK.CAPSYM=LINK.CAPSYM?LINK.CAPSYM*2:16;LINK.SYM_S=realloc(LINK.SYM_S,sizeof(int)*LINK.CAPSYM);LINK.SYM_E=realloc(LINK.SYM_E,sizeof(int)*LINK.CAPSYM);LINK.SYM_LBL=realloc(LINK.SYM_LBL,sizeof(int)*LINK.CAPSYM);}
                LINK.SYM_S[LINK.NSYM]=e0; LINK.SYM_E[LINK.NSYM]=idx; LINK.SYM_LBL[LINK.NSYM]=v/4; LINK.NSYM++;
            } else {
                uint32_t sb[40]; int su=sym_emit(sb,0,rd,v);
                if(idx+su>progcap){ fprintf(stderr,"[asm] prog overflow sym idx=%d cap=%d\n",idx+su,progcap); exit(3); }
                pg_putn(idx,sb,su); idx+=su;
            }
            continue;
        }
        if(*s){
            if(idx+1>progcap){ fprintf(stderr,"[asm] prog overflow idx=%d cap=%d\n",idx,progcap); exit(3); }
            PGW(idx)=asm_line(s,idx); idx++;
        }
    }
    }
    ASM.ASM_FINAL=0;
    if(ASM.RELAX_HIT){
        fprintf(stderr,"[asm] internal: 编码轮新增弛豫标记（记录 slab 已按 T3 回收，不能重读）\n");
        exit(3);
    }
    if(idx!=*pn){                        /* DEF-RELAX-01：编码布局必须与计数布局逐槽一致，否则标签表全是陈旧坐标 */
        fprintf(stderr,"[asm] internal: 编码布局与计数布局不一致（编码 %d 槽，计数 %d 槽）\n",idx,*pn);
        exit(3);
    }
    if(ASM.NBADOP){
        const char*ig=getenv("TRV_ASM_UNKNOWN");
        for(int k=0;k<ASM.NBADOP&&k<4;k++)
            fprintf(stderr,"[asm] 无法识别的助记符: %s\n",ASM.BADOP[k]);
        if(ig&&!strcmp(ig,"ignore")){
            fprintf(stderr,"[asm] 警告：%d 行未知助记符已按 NOP 放过（TRV_ASM_UNKNOWN=ignore）\n",ASM.NBADOP);
        } else {
            fprintf(stderr,"[asm] %d 行助记符无法识别（不再静默生成 NOP；"
                           "确认无害可设 TRV_ASM_UNKNOWN=ignore）\n",ASM.NBADOP);
            exit(3);
        }
    }
    if(ASM.NBADREG){
        for(int k=0;k<ASM.NBADREG&&k<4;k++)
            fprintf(stderr,"[asm] 非法寄存器名: %s\n",ASM.BADREG[k]);
        fprintf(stderr,"[asm] %d 处寄存器名无法识别（不再由 putf 越界兜底；"
                       "合法名见 REGTAB：zero/x0..x31 与 ABI 别名 ra/sp/gp/tp/s0..s11/t0..t6/a0..a7；"
                       "本项无 ignore 开关——放行只会产出脏字）\n",ASM.NBADREG);
        exit(3);
    }
    if(ASM.NUNDEF_LBLS){
        const char *un=getenv("TRV_UNRESOLVED");
        int ignore = un&&!strcmp(un,"ignore-all");
        for(int k=0;k<ASM.NUNDEF_LBLS;k++)
            fprintf(stderr,"[asm] undefined label '%s'\n",ASM.UNDEF_LBLS[k]);
        if(!ignore){
            fprintf(stderr,"link error: %d 个未定义引用（目标文件允许，最终可执行链接不允许；"
                            "部分链接可显式设 TRV_UNRESOLVED=ignore-all）\n",ASM.NUNDEF_LBLS);
            exit(3);
        }
        fprintf(stderr,"[asm] 警告：%d 个未定义引用按 TRV_UNRESOLVED=ignore-all 放行，"
                        "对应调用点被编成跳转到自身\n",ASM.NUNDEF_LBLS);
    }
    if(!ASM.RELAX_HIT){ encoded=1; break; }
    ASM.RELAX_HIT=0;                /* 外层重迭代：prog 缓冲留给下一轮按需复用，不再释放 */
    } /* outer：弛豫布局再迭代 */
    if(!encoded){                   /* DEF-RELAX-01：编码轮到上限仍在发现越窗 = 定点没收敛，不得带着半成品返回 */
        fprintf(stderr,"[asm] internal: 弛豫布局外层迭代到上限（6 轮）编码轮仍有新标记\n");
        exit(3);
    }
    if(MAPF) fclose(MAPF);
    return (uint32_t*)PG_BLK;    /* 块表地址恒非空：旧 prog 判据沿用 */
}

/* ---- TRV2 发射（B1① 正式化）：槽制 prog → tryte delta 重写 → 流写出 ----
 * 1) 宽度表（首 tryte %27>=23 → TC 3 / 否则 4）
 * 2) 分支/跳转 imm：slot delta → tryte delta（BR 六向 + JAL + TC sf3/4）
 * 3) 函数地址常量段：sym_emit 展开值 slot*4 → 新流偏移（值变小 → 序列
 *    缩短时以 NOP(ADDI zero,zero,0) 填充原跨度，槽位稳定）
 * 4) pack_stream + 写 TRV2 容器（段表与 TRV1 同构——数据地址不受流打包影响） */
static void put_u32(FILE*f,uint32_t v);
static int tc_getf(uint32_t v,int lo,int hi){
    uint32_t p=1,m=1;
    for(int i=0;i<lo;i++) p*=3;
    for(int i=0;i<hi-lo+1;i++) m*=3;
    return (int)((v/p)%m);
}
/* ---- TRV2 发射（B1① 正式化）：槽制 prog → tryte delta 重写 → 流写出 ----
 * 1) 宽度表（首 tryte %27>=23 → TC 3 / 否则 4）
 * 2) 跳转 imm：slot delta → tryte delta（BR 六向 + JAL + TC sf3/4）
 * 3) 函数地址常量段：sym_emit 展开值 slot*4 → 新流偏移（值变小 → 序列
 *    缩短以 NOP=ADDI zero,zero,0 填充，槽位稳定——词 0 非法不可用作填充）
 * 4) pack 流 + 写 TRV2 容器（段表与 TRV1 同构——数据地址不受流打包影响） */
static int write_trv2(const char*path,uint32_t*prog,int n){
    (void)prog;                         /* W4.1 起槽数据在块表（PGW）：形参保留，调用点与锚不变 */
    /* M3-02 B1-0（allocator 前置）：w 宽度表退役——它只用于累计 off（此后从未再读），
     * 循环内局部 ww 即可，省 1.44M。
     * 2026-12-15 DEF-OFF-CLIFF-01：off[] 原是 n+1 个 long long（每槽 9 tryte），
     * 自举时一次请求 2,069,271；cg_out_release 之后最大空闲块只剩约 913k 余量，
     * 源码再涨几十行就会首次适配失败 → brk 一次性 +2.07M（穿 50% 红线）。
     * 改成**检查点表**：每 OFF_CHK 槽存一个累计偏移，槽内偏移按当前槽宽就地重算。
     * 槽宽在指令重写前后稳定（实测 n=229,918 变化 0 次），故就地重算与原表逐槽等价，
     * 输出字节不变；单次请求降到 n/OFF_CHK 项（自举 129k tryte，余量近乎无穷）。
     * 用宏而不是新函数：自举堆对「新增函数符号」敏感（RFC-M4-01 §七-1 实测 840k 台阶）。 */
#define OFF_CHK 16
#define OFF_SCAN(chk,prog,idx,acc) do{ int _c=(idx)/OFF_CHK,_b=_c*OFF_CHK; \
        (acc)=(chk)[_c]; \
        for(int _k=_b;_k<(idx);_k++) (acc)+=((PGW(_k)%243)%27>=23)?3:4; }while(0)
    int nchk=n/OFF_CHK+2;
    long long *chk=malloc(sizeof(long long)*(size_t)nchk);
    if(!chk){                        /* 未检查时 NULL 写会砸穿零页/全局/栈底（实测） */
        fprintf(stderr,"trirv_cc: out of memory（write_trv2: n=%d）\n",n);
        return 1;
    }
    long long off_total0=0;       /* 重写前的总长（写检查点表时顺带算） */
    {   /* 检查点表：chk[c] = 槽 c*OFF_CHK 的累计 tryte 偏移 */
        long long acc=0;
        chk[0]=0;
        for(int i=0;i<n;i++){
            acc+=((PGW(i)%243)%27>=23)?3:4;
            if((i+1)%OFF_CHK==0) chk[(i+1)/OFF_CHK]=acc;
        }
        off_total0=acc;
    }
    const uint32_t P8=6561u,P17=129140163u,P7=2187u,P3=27u;   /* 3^8 3^17 3^7 3^3 */
    long long offi=0, offprev=0;     /* 槽 i 的累计偏移（宽度重写前后稳定，按槽累加） */
    for(int i=0;i<n;i++){
        uint32_t v=PGW(i);
        int wwi=((v%243)%27>=23)?3:4;
        offi=offprev; offprev+=wwi;
        if((v%243)%27>=23){                              /* TC：sf3/4 分支重编 */
            int sf=tc_getf(v,3,4);
            if(sf==5){                                   /* C-J/C-JAL：imm9 槽距→tryte 距 */
                int t6=tc_getf(v,6,6),t7=tc_getf(v,7,7),hi=tc_getf(v,8,14);
                int imm9=t6+3*t7+hi*9;
                int delta=imm9<=9841?imm9:imm9-19683;
                int tgt=i+delta;
                if(tgt<0||tgt>n){fprintf(stderr,"TRV2: C-J 越界 slot%d\n",i);return 1;}
                long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
                if(nd<-9841||nd>9841){fprintf(stderr,"TRV2: C-J 超 imm9 slot%d %lld\n",i,nd);return 1;}
                int nim=(int)((nd%19683+19683)%19683);
                PGW(i)=v+(uint32_t)(nim%9-t6-3*t7)*(uint32_t)729u
                          +(uint32_t)(nim/9-hi)*(uint32_t)6561u;
            } else if(sf==3||sf==4){
                int imm=tc_getf(v,8,14);
                int delta=imm<=1093?imm:imm-2187;
                int tgt=i+delta;
                if(tgt<0||tgt>n){fprintf(stderr,"TRV2: TC 分支越界 slot%d\n",i);return 1;}
                long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
                if(nd<-1093||nd>1093){fprintf(stderr,"TRV2: TC 分支超窗 slot%d %lld\n",i,nd);return 1;}
                int nim=(int)((nd%2187+2187)%2187);
                PGW(i)=v+(uint32_t)(nim-imm)*P8;
            }
            continue;
        }
        int op=(int)(v%27);
        if(op==4){                                       /* BR：imm7=t17..19*81+t3..6 */
            int lo=tc_getf(v,3,6),hi=tc_getf(v,17,19);
            int imm=hi*81+lo;
            int delta=imm<=1093?imm:imm-2187;
            int tgt=i+delta;
            if(tgt<0||tgt>n){fprintf(stderr,"TRV2: 分支越界 slot%d\n",i);return 1;}
            long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
            if(nd<-1093||nd>1093){fprintf(stderr,"TRV2: 分支超 delta7 slot%d %lld\n",i,nd);return 1;}
            int nim=(int)((nd%2187+2187)%2187);
            PGW(i)=v+(uint32_t)(nim/81-hi)*P17+(uint32_t)(nim%81-lo)*P3;
        } else if(op==5){                                /* JAL：imm13=t7..19 */
            int imm=tc_getf(v,7,19);
            int delta=imm<=797161?imm:imm-1594323;
            int tgt=i+delta;
            if(tgt<0||tgt>n){fprintf(stderr,"TRV2: JAL 越界 slot%d\n",i);return 1;}
            long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
            if(nd<-797161||nd>797161){fprintf(stderr,"TRV2: JAL 超 imm13 slot%d (%lld)\n",i,nd);return 1;}
            int nim=(int)((nd%1594323+1594323)%1594323);
            PGW(i)=v+(uint32_t)(nim-imm)*P7;
        }
    }
    /* 函数地址常量段重编：rd 取自段首词 t3..6；缩短部分填 NOP（词值 1=ADDI zero,zero,0） */
    uint32_t NOP=0; NOP=putf(NOP,0,2,1);
    for(int s=0;s<LINK.NSYM;s++){
        long long nv; OFF_SCAN(chk,prog,LINK.SYM_LBL[s],nv);
        int e0=LINK.SYM_S[s],e1=LINK.SYM_E[s];
        int rd=tc_getf(PGW(e0),3,6);
        uint32_t buf[8];
        int used=sym_emit(buf,0,rd,nv);
        if(used>e1-e0){fprintf(stderr,"TRV2: sym 段溢出 slot%d\n",e0);return 1;}
        for(int i=e0;i<e1;i++)
            PGW(i)=(i-e0<used)?buf[i-e0]:NOP;
    }
    /* ARCH-TRAMPO：veneer LUI 槽随流重编。SYMRAW 记录为（槽号, 标签槽）：
     * 新地址 = off[标签槽]（write_trv2 的 off[] 已是 tryte 偏移，勿再 ×4——
     * 与上方 LINK.SYM 段重编 nv=off[SYM_LBL[s]] 同口径）。
     * veneer 前缀语义与 sym_emit_seg 一致：lo=%2187 越半则进位。
     * LUI 恒 4 tryte，槽宽不变；JALR 词不动。 */
    for(int s=0;s<LINK.NSYMRAW;s++){
        int e0=LINK.SYMRAW_S[s];
        long long taddr; OFF_SCAN(chk,prog,LINK.SYMRAW_L[s],taddr);
        long long h=taddr/2187, lo=taddr%2187; const long long HALF7=(2187-1)/2;
        if(lo>HALF7){ lo-=2187; h++; }
        PGW(e0)=encU(O_LUI,(int)h,28);
        /* lo 槽（e0+1，若 lo!=0）：与编码轮同判据刷新 */
        if(PGW(e0+1)%27==O_OPIMM && tc_getf(PGW(e0+1),9,12)==28 && tc_getf(PGW(e0+1),3,6)==28)
            PGW(e0+1)=encI(O_OPIMM,(int)lo,28,0,28);
    }
    FILE*f=fopen(path,"wb"); if(!f){perror("trv2");return 1;}
    fwrite("TRV2",1,4,f);
    { long long offtot; OFF_SCAN(chk,prog,n,offtot);
      put_u32(f,1); put_u32(f,(uint32_t)offtot); }
    {   /* 段数 = 字符串段 + 非零初始化全局段（与 TRV1 同构） */
        int nseg=CG.NSTR;
        for(int i=0;i<SYM.NGLOB;i++){ Global*g=&SYM.GLOBS[i];
            int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
            if(nz) nseg++; }
        put_u32(f,nseg);
    }
    /* 0.1.20：指令流先缓冲再一次 fwrite——guest stdio 无缓冲，逐 tryte fputc 会
     * 退化成每字节一次 write 系统调用（318KB → 318k 次）。
     * 2026-12-15：整条流缓冲 malloc(off[n]) 改成 64KB 分块——整块请求在自举时
     * 恰好顶过释放空洞（switch/for 后 n=229,262 时 off[n]=917,048），首次适配
     * 失败会把 brk 再抬 917k（49.9% 台阶的根因）；分块后输出字节不变。 */
    {
        unsigned char *stream=malloc(65536);
        long long sp=0;
        if(!stream){ fprintf(stderr,"trirv_cc: out of memory（write_trv2: stream）\n"); return 1; }
        for(int i=0;i<n;i++){
            int ww=((PGW(i)%243)%27>=23)?3:4;               /* 用重编后的最终词取宽 */
            uint32_t p=1;
            for(int j=0;j<ww;j++){
                uint32_t t=((uint32_t)PGW(i)/p)%243u;       /* 每 tryte 5 trit */
                stream[sp++]=(unsigned char)t;
                p*=243u;
            }
            if(sp>65536-4){ fwrite(stream,1,(size_t)sp,f); sp=0; }
        }
        if(sp) fwrite(stream,1,(size_t)sp,f);
        free(stream);
    }
    /* 段表（与 TRV1 同构）：字符串段 + 非零初始化全局段 */
    {
        int addr=CG.STRSEG_START;
        for(int i=0;i<CG.NSTR;i++){
            put_u32(f,(uint32_t)addr); put_u32(f,(uint32_t)CG.STRLEN[i]);
            fwrite(CG.STRSEG[i],1,(size_t)CG.STRLEN[i],f);
            addr+=CG.STRLEN[i];
        }
    }
    for(int i=0;i<SYM.NGLOB;i++){
        Global*g=&SYM.GLOBS[i];
        int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
        if(!nz) continue;
        put_u32(f,(uint32_t)g->addr); put_u32(f,(uint32_t)g->size);
        fwrite(g->data,1,(size_t)g->size,f);
    }
    fclose(f);
    long long offtot_dbg=0; OFF_SCAN(chk,prog,n,offtot_dbg);
    {   /* 槽宽不变量自校验：重写只动 trit≥3，宽度（低 3 trit）不该变。
         * 一旦变了，写出的字节数与头部声明的长度就对不上（产物损坏）——当场报错，不写坏文件。 */
        long long tot1=0;
        for(int i=0;i<n;i++) tot1+=((PGW(i)%243)%27>=23)?3:4;
        if(tot1!=off_total0){
            fprintf(stderr,"trirv_cc: internal: TRV2 槽宽在重写中变化（%lld → %lld）\n",off_total0,tot1);
            return 1;
        }
    }
    if(getenv("TRV_TRV2_DEBUG"))
        fprintf(stderr,"[trv2] slots=%d stream=%lld bytes（槽制 %d 字节）\n",
                n,offtot_dbg,4*n);
    return 0;
}
/* 分配字符串常量地址 *//* 分配字符串常量地址 */
static void strings_walk(Node*n){
    if(!n) return;
    if(n->k==N_STR){
        n->straddr=CG.STRBASE; CG.STRBASE+=n->slen+1;       /* 段数据含结尾 NUL */
        n->strsym=CG.NSTR;                               /* 符号 = STRSEG 下标（跨单元符号化）*/
        GROW(CG.STRSEG,CG.CAPSTR,CG.NSTR,char*); GROW(CG.STRLEN,CG.CAPSTRLEN,CG.NSTR,int);
        {   char*buf=malloc((size_t)n->slen+1);
            memcpy(buf,n->s,(size_t)n->slen); buf[n->slen]=0;
            CG.STRSEG[CG.NSTR]=buf; CG.STRLEN[CG.NSTR]=n->slen+1; CG.NSTR++; }
        return;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) strings_walk(all[i]);   /* N_DOWHILE: cond/stmt 已覆盖 */
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) strings_walk(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) strings_walk(n->cx->args[i]);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) strings_walk(n->dx->dinit[i]);
}
/* M3-04-β：函数体字符串收集（遍历顺序与 strings_walk 完全一致；只登记不分配）。
 * occurrence 内容指针属于 lex 解码缓冲（ast_release 不释放 Node.s），AST 释放后仍有效。 */
static void strings_collect(Node*n){
    if(!n) return;
    if(n->k==N_STR){
        if(CG.NOCC>=CG.CAPOCC){
            int nc=CG.CAPOCC?CG.CAPOCC*2:64;
            CG.OCC_TXT=realloc(CG.OCC_TXT,(size_t)nc*sizeof(char*));
            CG.OCC_LEN=realloc(CG.OCC_LEN,(size_t)nc*sizeof(int));
            CG.OCC_K=realloc(CG.OCC_K,(size_t)nc*sizeof(int));
            if(!CG.OCC_TXT||!CG.OCC_LEN||!CG.OCC_K){
                fprintf(stderr,"trirv_cc: out of memory（字符串 occurrence 表）\n"); exit(125);
            }
            CG.CAPOCC=nc;
        }
        CG.OCC_TXT[CG.NOCC]=n->s;
        CG.OCC_LEN[CG.NOCC]=n->slen;
        CG.OCC_K[CG.NOCC]=-1;
        n->strsym=CG.NOCC;
        CG.NOCC++;
        return;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) strings_collect(all[i]);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) strings_collect(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) strings_collect(n->cx->args[i]);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) strings_collect(n->dx->dinit[i]);
}
/* M3-04-β：布局——先全局 init（原 strings_walk 序），再函数 occurrence（FNS 序）。
 * 结果 STRSEG 顺序与全量 strings_walk 逐字节一致。 */
static void strings_layout(void){
    if(HIR_INPUT_MODE){ hirl_strings_layout(); return; }
    for(int i=0;i<SYM.NGLOB;i++) if(SYM.GLOBS[i].init) strings_walk(SYM.GLOBS[i].init);
    for(int o=0;o<CG.NOCC;o++){
        int k=CG.NSTR;
        CG.OCC_K[o]=k;
        GROW(CG.STRSEG,CG.CAPSTR,CG.NSTR,char*);
        GROW(CG.STRLEN,CG.CAPSTRLEN,CG.NSTR,int);
        {   char*buf=malloc((size_t)CG.OCC_LEN[o]+1);
            memcpy(buf,CG.OCC_TXT[o],(size_t)CG.OCC_LEN[o]); buf[CG.OCC_LEN[o]]=0;
            CG.STRSEG[k]=buf; CG.STRLEN[k]=CG.OCC_LEN[o]+1; CG.NSTR++; }
        CG.STRBASE+=CG.OCC_LEN[o]+1;
    }
}
/* ===================== 能力闸门 =====================
 * 编译器只承诺它真正实现的语义。对未实现特性（数组寻址、结构体成员、
 * 变参、栈传参...）必须显式拒绝——返回非零退出码，由统一后端回退到
 * Python 参考实现。宁可慢，也不能静默生成错误代码。
 */
/* gate_check（位运算/移位工作寄存器预扫描）已于 2026-11-22 随方案 A 退役：
 * 本征直发零工作寄存器，无需按函数预扫 AST 抢占 callee-saved。 */

/* 0.1.20：TRV 容器是 octet 口径；本征三进制方言里 & 是 TAND、>> 是 ÷3^k，
 * 不能拿来做字节拆分。改为纯整数除法（宿主 32-bit / guest 45-trit 同结果）。
 * 243..255 的 octet 由 binary stdio 的 fputc 编码成 2 tryte 写文件。 */
static void put_u32(FILE*f,uint32_t v){
    fputc((int)(v % 256u),f);
    fputc((int)((v / 256u) % 256u),f);
    fputc((int)((v / 65536u) % 256u),f);
    fputc((int)((v / 16777216u) % 256u),f);
}

/* 0.1.21：解析后一次性 AST 深度检查（显式栈 DFS，零递归）。
 * parse 深度帽只约束嵌套语法；左深链（1+1+…）是迭代解析出来的，但后续
 * collect_decls/strings_walk/eval/gen_stmt 都按 AST 深度递归。在任何递归
 * 遍历之前用本检查统一拒绝，guest 栈不再承担未定义深度（旧行为：深链
 * 溢出踩堆 → 乱码 token / duplicate main 静默错码）。 */
typedef struct { Node *n; int d; } AstFrame;
/* 子节点入栈（显式栈，不递归；扩容倍增） */
static void ast_push(AstFrame **st, int *sp, int *cap, Node *c, int d){
    if (!c) return;
    if (*sp >= *cap) {
        *cap *= 2;
        *st = realloc(*st, (size_t)(*cap) * sizeof(AstFrame));
    }
    (*st)[*sp].n = c;
    (*st)[*sp].d = d;
    (*sp)++;
}
static int ast_depth_ok(Node *root){
    int cap = 256, sp = 0;
    AstFrame *st = malloc((size_t)cap * sizeof(AstFrame));
    ast_push(&st, &sp, &cap, root, 1);
    while (sp > 0) {
        AstFrame f = st[--sp];
        Node *n = f.n;
        if (!n) continue;
        if (f.d > AST_DEPTH_MAX) { free(st); return 0; }
        ast_push(&st, &sp, &cap, n->l, f.d + 1);
        ast_push(&st, &sp, &cap, n->r, f.d + 1);
        ast_push(&st, &sp, &cap, n->e, f.d + 1);
        ast_push(&st, &sp, &cap, n->cond, f.d + 1);
        ast_push(&st, &sp, &cap, n->then, f.d + 1);
        ast_push(&st, &sp, &cap, n->els, f.d + 1);
        ast_push(&st, &sp, &cap, n->init, f.d + 1);
        ast_push(&st, &sp, &cap, n->step, f.d + 1);
        ast_push(&st, &sp, &cap, n->expr, f.d + 1);
        ast_push(&st, &sp, &cap, n->stmt, f.d + 1);
        if (n->fx) ast_push(&st, &sp, &cap, n->fx->fbody, f.d + 1);
        if (n->lx) for (int i = 0; i < n->lx->nitems; i++)
            ast_push(&st, &sp, &cap, n->lx->items[i], f.d + 1);
        if (n->cx) for (int i = 0; i < n->cx->nargs; i++)
            ast_push(&st, &sp, &cap, n->cx->args[i], f.d + 1);
        if (n->dx && n->dx->dinit) for (int i = 0; i < n->dx->ndecls; i++)
            ast_push(&st, &sp, &cap, n->dx->dinit[i], f.d + 1);
    }
    free(st);
    return 1;
}
/* AST 释放（2026-12-05 容量根修）。代码生成 + 未定义引用扫描之后，函数体 AST
   即死；全局初值 AST 在 gen_glob_data 之后即死。此前从不释放：自举编译器编译
   自身时 AST、token、OUT 文本并存，堆占用逼近 guest 内存上限（实测 99.86%），
   write_trv2 末段两笔大分配失败返回 NULL、未检查即写——砸穿低地址区（零页/
   全局/栈底），main 栈帧被毁、返回地址失效，VM 以 exit 0 停机且无产物。
   释放标记借 k 字段的 N_REL_QUEUED / N_REL_KEEP（M2-1 之前借 sret_off 的 -2/-3），
   防同一 Node 被两处引用时重复 free。keep=1 时保留根节点本体（fbody!=NULL 仍是
   "本单元有体"的判据）。字符串属 token，不释放；Type 对象驻留，不释放；
   负载结构（dx/lx/cx）属持久池，不释放——这里回收节点本体与负载里的动态数组。 */
static void ast_release(Node *n, int keep){
    if(!n||n->k==N_FUNC||n->k>=N_REL_QUEUED) return;  /* 已在释放队列 / 已保留的根 */
    n->k=keep?N_REL_KEEP:N_REL_QUEUED;
    /* 只入队、不在遍历中 free：同一 Node 被两个字段引用（别名）时，第二次
       到访必须还能读到标记——先 free 会让标记随内存失效（ASan 实测 UAF）。 */
    if(LINK.REL_N>=LINK.REL_CAP){ LINK.REL_CAP=LINK.REL_CAP?LINK.REL_CAP*2:1024;
        LINK.REL_Q=realloc(LINK.REL_Q,sizeof(Node*)*(size_t)LINK.REL_CAP);
        if(!LINK.REL_Q){ fprintf(stderr,"trirv_cc: out of memory（ast_release）\n"); exit(125); } }
    LINK.REL_Q[LINK.REL_N++]=n;
    ast_release(n->l,0); ast_release(n->r,0); ast_release(n->e,0);
    ast_release(n->cond,0); ast_release(n->then,0); ast_release(n->els,0);
    ast_release(n->init,0); ast_release(n->step,0); ast_release(n->expr,0);
    ast_release(n->stmt,0);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_release(n->lx->items[i],0);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) ast_release(n->cx->args[i],0);
    if(n->dx){
        NodeDeclExt *dx=n->dx;
        if(dx->dinit) for(int i=0;i<dx->ndecls;i++) ast_release(dx->dinit[i],0);
        if(dx->dvla_dims) for(int i=0;i<dx->ndecls;i++){      /* P3 VLA：每声明一组维度表达式 */
            if(!dx->dvla_dims[i]) continue;
            for(int d=0;dx->dvla_ndims&&d<dx->dvla_ndims[i];d++) ast_release(dx->dvla_dims[i][d],0);
            free(dx->dvla_dims[i]); dx->dvla_dims[i]=NULL;
        }
    }
    if(keep){                        /* 根节点保留本体：清空子引用与数组 */
        n->l=n->r=n->e=n->cond=n->then=n->els=n->init=n->step=n->expr=n->stmt=NULL;
        if(n->lx){ free(n->lx->items); n->lx->items=NULL; n->lx->nitems=0; }
        if(n->cx){ free(n->cx->args); n->cx->args=NULL; n->cx->nargs=0; }
        if(n->dx&&n->dx->dinit){ free(n->dx->dinit); n->dx->dinit=NULL; }
    }
}
/* 真正释放：每个函数体 gen 完立即 flush，队列只装得下一个函数的节点。 */
static void ast_release_flush(void){
    for(int i=0;i<LINK.REL_N;i++){
        Node *n=LINK.REL_Q[i];
        if(n->k==N_REL_KEEP) continue;
        if(n->lx) free(n->lx->items);
        if(n->cx) free(n->cx->args);
        if(n->dx){
            free(n->dx->dinit); free(n->dx->dnames); free(n->dx->dtypes); free(n->dx->dgnames);
            free(n->dx->dvla_dims); free(n->dx->dvla_ndims); free(n->dx->dtypes_adt);
        }
        free(n);
    }
    LINK.REL_N=0;
}
static int ast_deep_check(void){
    for (int i = 0; i < SYM.NFN; i++) {
        if (!symfn_ast(i)) continue;   /* RFC-M4-04：HIR 条目不挂假 AST */
        if (!ast_depth_ok(symfn_ast(i))) {
            fprintf(stderr, "AST too deep (>%d) in function '%s'\n",
                    AST_DEPTH_MAX, symfn_name(i) ? symfn_name(i) : "?");
            return 0;
        }
    }
    for (int i = 0; i < SYM.NGLOB; i++)
        if (!ast_depth_ok(SYM.GLOBS[i].init)) {
            fprintf(stderr, "AST too deep (>%d) in global '%s'\n",
                    AST_DEPTH_MAX, SYM.GLOBS[i].name);
            return 0;
        }
    return 1;
}

/* CompileCtx 初始化（M2-2/S3）：聚合各模块实例的指针，并**显式**写出全部非零默认值。
 * 模块实例都是零初始化的静态对象，声明处不带初值；凡原 static 带非零初值的字段只在这里赋值。 */
static void cx_init(void){
    CX.relax=&ASM;
    CX.lex=&LEX;
    CX.pp=&PP;
    CX.sym=&SYM;
    CX.cg=&CG;
    CX.link=&LINK;
    CX.perm=&SYM.EXT_POOL;
    CX.fn_tmp=0;
    CX.types=0;
    CX.err_cnt=0; CX.err_bad=0; CX.err_cap=20; CX.diag_buf=0;   /* 错误上限 20：到即温和中止 */
    /* 非零默认值（原声明初值，共 11 项）*/
    ASM.COMPACT_MODE = -1;
    LEX.LEXLINE = 1;
    SYM.SVAL_STRSYM = -1;
    CG.STRBASE = 100;
    CG.GLOB_END = 200;
    CG.STRSEG_START = 100;
    CG.PP_POOL[0] = 18;
    CG.PP_POOL[1] = 19;
    CG.PP_POOL[2] = 20;
    CG.PP_POOL[3] = 21;
    CG.PP_POOL[4] = 22;
    CG.PP_POOL[5] = 9;
    CG.PP_POOL[6] = -1;
    CG.PP_POOL[7] = -1;
    CG.reg_pool_n = 6;
    CG.PP_SAVED = 1;
    CG.TPOOL[0] = 5;
    CG.TPOOL[1] = 6;
    CG.TPOOL[2] = 7;
    CG.TPOOL[3] = 28;
    CG.TPOOL[4] = 29;
    CG.TPOOL[5] = 30;
    CG.TPOOL[6] = 27;
    CG.TN = 7;
    CG.TSRC_CUR = TY_SRC_NA;   /* M3-3c：函数下降之外的发射（序言/尾声/_start/导入体）默认不适用 */
}

int main(int argc,char**argv){
    cx_init();
    { int hm0 = hirl_flag_strip(&argc, argv, "--hir"); if(hm0) HIR_INPUT_MODE = 2; }
    { int hm = hirl_flag_strip(&argc, argv, "--hir"); (void)hm; }
    { const char*st=getenv("TRV_REC_SELFTEST");          /* M3-3c A08 白盒探针 */
      if(st&&*st) return rec_tsrc_selftest()?90:0; }
    { const char*st=getenv("TRV_HIR_SELFTEST");          /* M3-3c A12/A13/A15 白盒探针：层 1 + 层 2 + 阶段判定 */
      if(st&&*st){ int b1=hir_l1_selftest(); int b2=hir_l2_selftest(); int b3=hir_stage_selftest();
                   return (b1+b2+b3)?91:0; } }
#ifdef TRV_HIR_SELFTEST
    { const char*st=getenv("TRV_HIR_NODE_SELFTEST");     /* M3-06：Typed-HIR 构造层自检 */
      if(st&&*st) return hir_selftest(); }
#endif
    { const char*st=getenv("TRV_FREG_SELFTEST");     /* 02b-0：F 寄存器面（FRTAB + freg_ck） */
      if(st&&*st) return freg_selftest()?92:0; }
    { const char*st=getenv("TRV_FCODE_SELFTEST");    /* B3-1：F 算术机器码与权威 ISA 逐位一致 */
      if(st&&*st) return fcode_selftest()?94:0; }
    { const char*st=getenv("TRV_FMEM_SELFTEST");     /* B3-2：F 访存机器码与混合编号空间自检 */
      if(st&&*st) return fmem_selftest()?95:0; }
    { const char*st=getenv("TRV_TF45ENC_SELFTEST");  /* B3-3a：binary64→TF45 编码与权威 oracle 逐位一致 */
      if(st&&*st) return tf45_selftest()?96:0; }
    { const char*st=getenv("TRV_FPARSE_SELFTEST");   /* B3-4/U1-1：十进制文本→TF45 raw 三进制原生解析 */
      if(st&&*st) return tfparse_selftest()?98:0; }
    { const char*in=getenv("TRV_FPARSE_IN");         /* B4.5-0′：逐字面量白盒（tests/cc_fparse_edge.py）。
                                                     * 以 '|' 分隔；每个字面量一行 "FP <hi> <lo> <rc> <kind> <consumed> <path> <werr>"。
                                                     * TRV_FPARSE_KMAX 把进大数的有效数字上限调小（不低于 TRV_DL_KMIN），
                                                     * 逼短字面量走尾部精确细化；TRV_FPARSE_NOWIN=1 关闭窗口路径——
                                                     * 同一批字面量开关两版的输出必须逐字节相同（层 5′ 的同构对拍）。 */
      if(in&&*in){
          const char*p=in; const char*km=getenv("TRV_FPARSE_KMAX"); const char*nw=getenv("TRV_FPARSE_NOWIN");
          if(km&&*km){ int v=atoi(km); if(v>0) trv_dl_kmax=v; }
          if(nw&&*nw) trv_dl_window=0;
          for(;;){
              const char*q=p; while(*q&&*q!='|') q++;      /* 手写扫描不用 strchr：ty_strchr 棘轮只降不升（实现标准锁 L 节）*/
              int len=*q?(int)(q-p):(int)strlen(p);
              TrvDlOut o;
              int rc=trv_declit(p,len,1,&o);
              fprintf(stderr,"FP %llu %llu %d %d %d %d %d\n",(unsigned long long)o.hi,(unsigned long long)o.lo,rc,o.kind,o.consumed,o.path,o.werr);
              if(!*q) break;
              p=q+1;
          }
          return 0;
      } }
    { const char*st=getenv("TRV_FVAL_SELFTEST");     /* B3-3b：freg 值域设施（混合编号/8槽池/算术搬运FCVT逐位对拍） */
      if(st&&*st) return fval_selftest()?97:0; }
    { const char*st=getenv("TRV_HIR_SLOT_SELFTEST"); /* F3-b：T11 帧槽范围/类型自检 5 例 */
      if(st&&*st) return hr_slot_selftest()?99:0; }
    { const char*st=getenv("TRV_HIR_L3_SELFTEST");   /* M3-3d-2（O-1c）：层 3 冲突访问矩阵 12 例 */
      if(st&&*st) return hir_l3_selftest()?93:0; }
    CX.types=type_ctx_new(NULL);
    complex_struct_init();
    if(argc<3){ fprintf(stderr,"usage: %s <src.c> <out.trv> [out.asm] [-l lib.c ...]\n",argv[0]); return 1; }
    /* 0.1.16：位置参数与选项顺序无关——把前两个非选项挪到 argv[1]/[2]，
     * 第三个（可选汇编 dump）挪到 argv[3]。-l/-I 及其值不参与定位。 */
    {
        int pos[8], np=0;
        for(int i=1;i<argc;i++){
            if(!strcmp(argv[i],"-l")||!strcmp(argv[i],"-I")){ i++; continue; }
            if(argv[i][0]=='-'&&argv[i][1]=='I') continue;
            if(np<8) pos[np++]=i;
        }
        if(np<2){ fprintf(stderr,"missing src/out\n"); return 1; }
        for(int k=0;k<np&&k<3;k++){
            int dst=k+1;
            if(pos[k]!=dst){ char*t=argv[dst]; argv[dst]=argv[pos[k]]; argv[pos[k]]=t; }
        }
    }
    /* 多文件（mini 链接器）：-l 库文件与主文件按序拼接成一个翻译单元。
     * C 的链接语义中最常用的"先原型后定义 + 重复定义检测"由此获得：
     *   - 顺序：命令行出现顺序（-l 库在前、主文件在后也支持）
     *   - 重复函数定义：parse_program 检测 FNS 重名 -> 报错
     *   - 调用先于定义：两遍代码生成兜底（前向引用已解决） */
    static char **TRVO_PATHS; static int NTVOP, CAPTVOP;   /* 待导入的 .trvo */
    /* 0.1.15：-I 先全量收集（源文件在其后处理，顺序无关） */
    for(int ii=1;ii<argc;ii++){
        if(!strcmp(argv[ii],"-I")&&ii+1<argc){
            if(PP.NPPINC<16) PP.PP_INC[PP.NPPINC++]=pp_strdup(argv[ii+1]);
        } else if(argv[ii][0]=='-'&&argv[ii][1]=='I'&&argv[ii][2]){
            if(PP.NPPINC<16) PP.PP_INC[PP.NPPINC++]=pp_strdup(argv[ii]+2);
        }
    }
    /* 3a-1b-1：TRV_TOK_SELFTEST 段表自检的 include 兜底。
     * 自检在宿主直接运行，脚本命令不带构建脚本的 -I（diffid 的 self 输入带
     * -I cpp/c/port，见 tmp/routeb/step9/diffid.py:42）；这里按源文件位置补同一
     * 个 port 目录，使自检看到与自编译一致的 token 流。仅环境变量置位时生效：
     * 正常编译与产物零影响。 */
    if(getenv("TRV_TOK_SELFTEST") && PP.NPPINC<16){
        char *d1=pp_dirname(argv[1]);   /* <root>/cc 或 <root>/tests */
        char *d2=pp_dirname(d1);        /* <root>；不用 ".."——VM 沙箱拒绝带 .. 的路径 */
        char ib[2048];
        snprintf(ib,sizeof(ib),"%s/cpp/c/port",d2);
        PP.PP_INC[PP.NPPINC++]=pp_strdup(ib);
        free(d1); free(d2);
    }
    if(HIR_INPUT_MODE == 2){
        if(hirl_main(argc, argv, &TRVO_PATHS, &NTVOP, &CAPTVOP)) return 1;
    } else {
    {   /* 拼接所有源文件 */
        long total=0;
        int *sizes=malloc(sizeof(int)*(size_t)argc);
        char **bufs=malloc(sizeof(char*)*(size_t)argc);
        int nf=0;
        for(int ai=1;ai<argc;ai++){
            if(!strcmp(argv[ai],"-l")){ ai++;
                if(ai>=argc){ fprintf(stderr,"-l needs file\n"); return 1; }
            } else if(!strcmp(argv[ai],"-I")){ ai++; continue;
            } else if(argv[ai][0]=='-'&&argv[ai][1]=='I'){
                continue;
            } else if(ai!=1) continue;   /* 只认 argv[1]（主文件）与 -l */
            {   /* .trvo 输入：不入拼接缓冲，登记延后导入 */
                size_t L=strlen(argv[ai]);
                if(L>5&&!strcmp(argv[ai]+L-5,".trvo")){
                    TRVO_PATHS=grow(TRVO_PATHS,&CAPTVOP,NTVOP,sizeof(char*));
                    TRVO_PATHS[NTVOP++]=strdup(argv[ai]);
                    continue;
                }
            }
            pp_reset();
            char*src=pp_file(argv[ai]);
            long sz=(long)strlen(src);
            if(sz==0||src[sz-1]!='\n'){ src[sz]='\n'; src[sz+1]=0; sz++; }   /* 拼接边界保证 */
            bufs[nf]=src; sizes[nf]=(int)sz; total+=sz; nf++;
        }
        char*src=malloc((size_t)total+1); long off=0;
        for(int i=0;i<nf;i++){ memcpy(src+off,bufs[i],(size_t)sizes[i]); off+=sizes[i]; }
        src[total]=0;
        lex(src);                      /* W5.1：初始化流式 lex；token 由 tok_at 按需推进（parse 期保活 src） */
        LEX.IPOS=0;
        if(getenv("TRV_LEX_EAGER")) lex_more(-1);   /* 测试/兜底：强制一次性 lex（默认关） */
        if(getenv("TRV_TOK_SELFTEST")){ lex_more(-1); tok_selftest(); }
        { for(int i=0;i<nf;i++) free(bufs[i]); }
        pp_free_state();               /* W5.1b-3 T1：parse 前释放宏状态 */
        CG.IS_TRVO = strlen(argv[2])>5 && !strcmp(argv[2]+strlen(argv[2])-5,".trvo");
        parse_program();
        LEX.P=NULL; LEX.LEX_DONE=1; free(src);
        if(getenv("TRV_TABLE_DEBUG"))
            fprintf(stderr,"[tables] parse-end VMT=%d/%d VOLP=%d/%d ALND=%d/%d DESG=%d/%d NDEFER=%d EXT live=%d peak=%d VOLP peak=%d ALND peak=%d\n",
                    SYM.NVMT,SYM.CAPVMT,SYM.NVOLP,SYM.CAPVOLP,SYM.NALND,SYM.CAPALND,SYM.NDESG,SYM.CAPDESG,SYM.NDEFER,
                    (int)SYM.EXT_POOL.live,(int)SYM.EXT_POOL.peak,SYM.VOLP_PEAK,SYM.ALND_PEAK);
        if(getenv("TRV_TABLE_DEBUG")) fprintf(stderr,"[tables] seg_freed=%d nseg=%d ntok=%d seg_live=%d seg_live_peak=%d\n",
                TOK_SEG_FREED,LEX.NSEG,LEX.NTOK,LEX.SEG_LIVE,LEX.SEG_LIVE_PEAK);
        err_gate();                /* S4：前端出过错——不进代码生成、不留产物 */
        if (!ast_deep_check()) exit(1);   /* 0.1.21：递归遍历前的总闸 */
        /* 此后不再读 token（AST 只借用 token 的字符串指针，字符串各自独立分配，不随段释放）；
           预处理文本同理。W5.1 按需词法下 token 段在 parse 期已随语句/顶层边界回收，
           这里只清理 EOF 前未到回收线的尾段并复位段计数（free 不降 brk，峰值以历史高水位为准）。
           token 段峰值由 LEX.SEG_LIVE_PEAK 记录（TRV_TABLE_DEBUG 输出 seg_live_peak）；
           正常自编译热点不再由 4,096-token 段预分配主导；
           W5.1 验收与实测口径见 docs/arch/w5.1-token-segment-recon.md 与
           docs/arch/w5-merge-wall-measurement.md。 */
        { int si; for(si=0;si<LEX.NSEG;si++) if(LEX.SEG[si].tok){
              free(LEX.SEG[si].tok); LEX.SEG[si].tok=NULL; LEX.SEG[si].cap=0; LEX.SEG[si].base=0; LEX.SEG_LIVE--; } }
        LEX.NSEG=0; LEX.NTOK=0;
    }
    }
    /* 能力闸门：未实现特性直接拒绝，交由统一后端回退到 Python 参考实现。
     * struct 按值传参/返回已于 2026-11-19 实现（见 gen_func 的 prologue 拷贝与
     * N_RETURN 的 sret 拷贝），不再拦截。位运算/移位工作寄存器闸门
     * （gate_check 循环）已于 2026-11-22 随本征直发退役。 */
    /* A5a（2026-11-22）：导入体 LINE 的 JAL 符号引用同样受 UNDEF 检测——
     * 闭包导出不携带缺失上游时，链接期诚实报错（旧行为：导入体不扫描，
     * 缺失引用静默通过 → 运行期跳空）。syscall 内建豁免。 */
    for(int k2=0;k2<LINK.NTVO;k2++){
        const char*t=LINK.TVO_OUT[k2];
        if(!strncmp(t,"JAL ra, ",8)){
            const char*fn=t+8;
            int known=0;
            { int q; for(q=0;q<SYM.NFN;q++) if(!strcmp(symfn_name(q),fn)){known=1;break;} }
            if(!known && syscall_no((char*)fn)<0){
                fprintf(stderr,"link error: undefined reference to '%s' (in imported body)\n",fn);
                exit(1);
            }
        }
    }

    /* 函数名表（δ-1：清空后按完整 FNS 重建，含 TRVO 导入） */
    CG.NFNRET=0;
    for(int i=0;i<SYM.NFN;i++){
        GROW(CG.FNRETS,CG.CAPFNRET,CG.NFNRET,char*); GROW(CG.FNVARGS,CG.CAPFNVARGS,CG.NFNRET,int);
        GROW(CG.FNEYS,CG.CAPFNEYS,CG.NFNRET,char*);
        CG.FNRETS[CG.NFNRET]=symfn_rettype(i); CG.FNVARGS[CG.NFNRET]=symfn_variadic(i); CG.FNEYS[CG.NFNRET]=symfn_name(i);
        { Type **na=(Type**)realloc(CG.FNRET_ADT,sizeof(Type*)*(size_t)CG.CAPFNRET);   /* 与 FNRETS 同步扩容 */
          if(!na){ fprintf(stderr,"trirv_cc: out of memory（函数返回类型表）\n"); exit(125); }
          CG.FNRET_ADT=na; }
        CG.FNRET_ADT[CG.NFNRET]=symfn_ret_adt(i); CG.NFNRET++;
    }
    /* TRVO 目标文件导入：FNS/GLOBS/STRSEG 追加（在地址分配之前，
     * 让导入的全局/字符串参与统一布局；函数汇编体在 assemble 前 append）。 */
    for(int ti=0;ti<NTVOP;ti++) tvo_import(TRVO_PATHS[ti]);

    /* 0.1.20：局部 static 必须在全局地址分配之前提升为 BSS 全局 */
    /* M3-04-β：hoisted static 在 tvo_import 之后按 FNS 顺序合并——保持
       「文件全局 → 导入全局 → hoisted」的地址序（与全量 hoist 时代一致）。 */
    for(int i=0;i<SYM.NHGLOB;i++){
        GROW(SYM.GLOBS,SYM.CAPGLOB,SYM.NGLOB,Global);
        SYM.GLOBS[SYM.NGLOB++]=SYM.HGLOB[i];
    }
    free(SYM.HGLOB); SYM.HGLOB=NULL; SYM.NHGLOB=0; SYM.CAPHGLOB=0;

    /* DEF-GLOB-CL-01：文件作用域复合字面量下降为匿名全局 + 按值剥开。必须在地址分配前，
       且必须在 TRVO 导入 / static 提升之后，匿名对象才和它们一起进统一布局。 */
    gcl_lower_globals();
    /* 全局变量：地址分配 -> 字符串段接在其后 -> 数据生成（依赖字符串地址） */
    assign_glob_addrs();
    CG.STRSEG_START = CG.GLOB_END;              /* 字符串段写出起点=全局区末尾（导入串在最前） */
    /* 字符串地址分配：先扫全局初始化表达式（指针 -> 字符串字面量），
       再扫所有函数体 */
    strings_layout();                       /* M3-04-β：GLOB init 先、函数 occurrence 后（原 strings_walk 序） */
    /* C2 内存映射纪律（2026-11-22）：数据区顶（全局+字符串末尾）不得越过栈基址。
       旧行为：静默编译 → 栈帧与静态数据重叠 → 运行期互相踩踏（静默错码）。
       布局：数据 200..STACK_BASE-1（GBASE=200 起全局、字符串接后），栈向上。 */
    if (CG.STRBASE > TRI_STACK_BASE) {
        fprintf(stderr,
                "UNSUPPORTED: 数据区顶 %d 越过栈基址 %d——全局/字符串过大 "
                "（内存映射：数据 %d..%d，栈 %d+；需内存映射升级或缩小静态数据）\n",
                CG.STRBASE, TRI_STACK_BASE, GBASE, TRI_STACK_BASE - 1, TRI_STACK_BASE);
        exit(2);
    }
    gen_glob_data();
    err_gate();                /* DEF-DIAG-STRLEAF-01：全局 / static 的初值到这里才编码（第一道闸门之后），落位期的诊断
                                  在这里再拦一次——同样是出错即止、不留产物，也不导出 .trvo */
    /* 是否有用户定义的 __libc_start_main（决定 crt0 走 musl 链还是直连 main） */
    int have_lsm=0;
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),"__libc_start_main")) have_lsm=1;
    /* 第一遍的 _start（占位）；第二遍在上面循环里重新 emit。
     * 进程信息在零页固定地址（本 VM 栈向上生长，sp 惯例会立刻被第一帧覆盖，
     * 这是栈方向决定的必要偏差）：argc@0 argv@9（argv 数组首地址，元素是
     * 指针，数组本身在 VM 构造的镜像里） */
    emit_label("_start");
    if(have_lsm){
        /* TriRV 形态（与 musl 签名的差异见 crt.c 头注释）：
         * __libc_start_main(argc, argv) —— main 在同一编译单元，
         * lsm 直接 JAL main，不需要 main 指针参数（避免了
         * "main 地址"这个编译期前向引用问题）。 */
        emit_ldst("LW", 10, 0, 0);            /* argc */
        emit_ldst("LW", 11, 9, 0);            /* argv 数组地址 */
        emit_jal(RA, "__libc_start_main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    } else {
        /* 直连链：也按 RISC-V main 约定传 argc/argv（envp 不传，兼容旧程序） */
        emit_ldst("LW", 10, 0, 0);            /* argc */
        emit_ldst("LW", 11, 9, 0);            /* argv */
        emit_jal(RA, "main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    }
    /* 两遍生成：函数地址（fn_label_addr）依赖 OUT 里的标签行号，
     * 而 __libc_start_main 这类前向引用在第一遍时 main 还没生成。
     * 第一遍：_start + 每函数"标签+1条返回"占位，只为锁定标签行号；
     * 第二遍：清空重生成（此时 fn_label_addr 能查到正确地址）。 */
    {   /* 0.1.1c F8a：可执行 .trv 必须有 main（回审——空文件/缺 main
         * 曾静默产出；.trvo 目标文件豁免） */
        int is_trvo_out = strlen(argv[2])>5 &&
            !strcmp(argv[2]+strlen(argv[2])-5,".trvo");
        if(!is_trvo_out){
            int have_main=0;
            for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),"main")) have_main=1;
            if(!have_main){ fprintf(stderr,
                "no 'main' defined (executable output requires main)\n");
                exit(1); }
        }
    }
    /* M3-04-δ-2：单遍收口。streamed 函数已在 parse 期 Parse-Lower-Free；
       deferred 函数此刻在完整表（导入/合并/布局）上按 FNS 序后降。 */
    for(int d=0; d<SYM.NDEFER; d++){
        int fi=SYM.DEFER_FNS[d];
        if(fi>=0&&fi<SYM.NFN&&symfn_has_fbody(fi))
            lower_function_now(fi);
    }
    /* M3-04-δ：流式下降期登记的未定义引用，在 deferred 全部后降之后、
       以完整 FNS（含 TRVO 导入）核验——位置必须在此（旧链接期检查也是在
       全部函数 gen 完之后）。早期版本放在 tvo_import 后：deferred 函数的
       未定义引用登记不进这次检查，漏到汇编期才以「undefined label」报出。 */
    for(int u=0;u<CG.NPEND_UNDEF;u++){
        int known=0;
        for(int q=0;q<SYM.NFN;q++) if(!strcmp(symfn_name(q),CG.PEND_UNDEF_NAME[u])){known=1;break;}
        if(!known && !is_syscall_name(CG.PEND_UNDEF_NAME[u])){
            fprintf(stderr,"link error: undefined reference to '%s' (in %s)\n",
                    CG.PEND_UNDEF_NAME[u],CG.PEND_UNDEF_FN[u]);
            exit(1);
        }
    }
    free(CG.PEND_UNDEF_NAME); free(CG.PEND_UNDEF_FN);
    CG.PEND_UNDEF_NAME=NULL; CG.PEND_UNDEF_FN=NULL; CG.NPEND_UNDEF=0; CG.CAPPEND_UNDEF=0;
    for(int i=0;i<SYM.NGLOB;i++) ast_release(SYM.GLOBS[i].init,0);
    ast_release_flush();
    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=NULL;
    /* _start 合成块（顺序第一，固定标签不占 _L） */
    rec_block_begin();
    emit_label("_start");
    if(have_lsm){
        emit_ldst("LW", 10, 0, 0);
        emit_ldst("LW", 11, 9, 0);
        emit_jal(RA, "__libc_start_main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    } else {
        emit_ldst("LW", 10, 0, 0);
        emit_ldst("LW", 11, 9, 0);
        emit_jal(RA, "main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    }
    rec_block_end();
    relabel_fns_order(SYM.NFN);          /* _L 按 FNS 序重编号（TRVO 字节恒等） */
    free(CG.LBL_SEQ_FN); free(CG.LBL_SEQ_ATOM); CG.LBL_SEQ_FN=NULL; CG.LBL_SEQ_ATOM=NULL; CG.NLBL_SEQ=0; CG.CAPLBL_SEQ=0;
    rec_block_append_fblocks(SYM.NFN);   /* _start 块之后按 FNS 序平移函数块 */
    free(CG.FBLOCKS); CG.FBLOCKS=NULL; CG.NFBLOCKS=0;   /* W5.1b-3 T2：已平移完，数组不再读 */
    drop_jump_to_next();
    /* T10d TC 压缩发射：编码期选取在 asm_line（fmt==1/2 的 tc_compact()
     * 检查点），此处不再做文本层改写——OUT 文本保持规范全宽助记符，
     * asm dump / TRVO 导出 / 差分测试读到的都是同一份全宽口径；
     * TRV_COMPACT=1 只在编码字节层面生效。 */
    /* TRVO 导入的汇编体：两遍 gen 已定稿，append 到 OUT 末尾
     * （assemble_all 的标签扫描会自动解析它们之间的引用）。
     * 必须在 asm dump / peephole / assemble_all 之前。 */
    rec_block_begin();
    for(int i=0;i<LINK.NTVO;i++) out_emit_line(LINK.TVO_OUT[i]);
    free(LINK.TVO_OUT); LINK.TVO_OUT=NULL; LINK.NTVO=0; LINK.CAPTVO=0;
    rec_block_end();
    rec_concat_blocks();                 /* M3-04：块按序拼成扁平 RECF（消费端不变） */
    /* G-M3-1：拼接后、Pass 链前后各做一次独立整程序校验；空 Link 时零产物影响。 */
    if(!hir_pass_gate()) return 1;
    /* M3-3c 标记分布探针（TRV_TSRC_STAT=1，只报不写产物）：A09 覆盖率的机检口径 */
    if(getenv("TRV_TSRC_STAT")){
        int c[9];
        for(int i=0;i<9;i++) c[i]=0;
        for(int i=0;i<CG.NREC;i++){ int t=rec_tsrc(rec_getv(i)); if(t>=0&&t<9) c[t]++; }
        fprintf(stderr,"TSRC_STAT records=%d none=%d adt=%d temp=%d na=%d other=%d\n",
                CG.NREC,c[0],c[1],c[2],c[3],c[4]+c[5]+c[6]+c[7]+c[8]);
    }
    if(getenv("TRV_DUMP_ASM")){ for(int i=0;i<CG.NREC;i++){ char b[2048]; rec_text(rec_getv(i),b,sizeof(b)); fprintf(stderr,"%s\n",b); } }
    /* 第三个位置参数（可选）：把汇编文本写入文件。必须确认 argv[3] 不是
     * 选项——`-I cpp/c/port` 会把 "-I" 放在 argv[3]，旧实现遂在 cwd
     * 生成名为 "-I" 的 asm 垃圾文件（全量门禁多套件踩到）。 */
    if(argc>=4 && argv[3][0]!='-'){
        FILE*af=fopen(argv[3],"w");
        if(af){ for(int i=0;i<CG.NREC;i++){ char b[2048]; rec_text(rec_getv(i),b,sizeof(b)); fprintf(af,"%s\n",b); } fclose(af); }
    }
    /* 窥孔 copy-propagation 原型：目前正确性未达交付标准（跨指令寄存器状态维护
       不完整，个别程序会破坏循环终止），默认关闭。仅在 TRV_PEEP=1 时启用供研究。
       寄存器式代码生成本身已消除绝大部分栈搬运，是主要收益来源。 */
    if(getenv("TRV_PEEP")) peephole();
    rec_finalize();          /* M3-02：slab 收成单块，释放后给 off 留连续洞 */
    hir_verify_report();     /* A14：TRV_VERIFY_REPORT=1 时打印校验调用统计（只报，不影响产物） */
    /* 输出格式必须在汇编前定：TRV2（默认）的分支窗比 TRV1 窄，长分支弛豫
     * 决策要按最终格式做。2026-12-04 根修（自举 stage1 误编译根因）：此前
     * TRV2 路径先按 TRV1 窗汇编一次（结果丢弃），再按 TRV2 窗汇编第二次；
     * 符号地址展开记录（SYM_S 等与 NSYM）跨调用累加，write_trv2 把第一次调用的
     * 陈旧记录按旧布局槽位回写，覆盖无关指令（编译器自身 96k 指令里 34 槽
     * 被静默改写；小程序两次布局恰好相同故从未暴露）。现在只汇编一次，
     * assemble_all 入口另复位 NSYM 作纵深防御。 */
    int is_trvo = strlen(argv[2])>5 && !strcmp(argv[2]+strlen(argv[2])-5,".trvo");
    {   int is_trv2=1;
        const char*fmt=getenv("TRV_FORMAT");
        if(fmt&&!strcmp(fmt,"1")) is_trv2=0;
        ASM.OUT_FMT_TRV2=(is_trv2&&!is_trvo);
    }
    /* TRVO 导出不消费汇编结果（导出的是 OUT 文本行与全局数据）。目标文件允许未定义
     * 引用（留给链接期），而最终编码轮的未定义标签现为硬错误（见 ASM_FINAL）——库单元
     * 的 _start 里 `JAL ra, main` 并没有 main。导出模式因此不汇编。 */
    int n=0; uint32_t*prog=NULL;
    if(!is_trvo){
        prog=assemble_all(&n);
        reloc_resolve(1);            /* 函数地址初值：标签地址此刻才最终确定（M2-3a B4） */
        if(prog) cg_out_release();   /* 映像已生成：行池与 OUT 让位给 write_trv2 的 w/off/stream */
    }

    /* TRVO 导出模式：输出文件以 .trvo 结尾时写中间格式（可再链接）。
     * 文本行式：FUNC/PARAM/LINE/GLOB/STR/LBLBASE/END。 */
    if(is_trvo){
        FILE*out=fopen(argv[2],"wb"); if(!out){perror("out");return 1;}
        fprintf(out,"TRVO 1\n");
        fprintf(out,"LBLBASE %d\n",CG.LBL);          /* 标签计数续接用 */
        for(int i=0;i<SYM.NGLOB;i++){
            /* 类型字段带长度前缀：类型名可含空白（long long[8] / struct P），按空白分词会把
               "long long[8]" 截成 "long"——导入端把后半截当 hex 解码、尺寸按 9 算，与后续
               全局重叠（2026-12-05 实测）。格式：GLOB <name> <tylen> <ty> <size> <align> <hex>：
               尺寸与 _Alignas 原始值随记录走，导入端不再按类型串重推（struct 在导入单元
               未必可见）。 */
            fprintf(out,"%s %s %d %s %d %d ",SYM.GLOBS[i].weak?"GLOBW":"GLOB",SYM.GLOBS[i].name,
                    (int)strlen(SYM.GLOBS[i].ty),SYM.GLOBS[i].ty,SYM.GLOBS[i].size,SYM.GLOBS[i].align);
            /* 初值字节 hex（gen_glob_data 后 data 有效；坑实录：曾不导初值——
               导入端 global_add(init=NULL) 全零，strtod_tri 的 SD_P34=3^34
               等常量全丢 → raw=0。真实管线此前全走源码拼接未触发。） */
            if(SYM.GLOBS[i].data)
                for(int b=0;b<SYM.GLOBS[i].size;b++)
                    fprintf(out,"%02x",SYM.GLOBS[i].data[b]);
            fprintf(out,"\n");
            /* 地址初值重定位：RELOC <off> <sym> <addend>。字符串目标写成本文件的 STR 序号
               （= STRSEG 下标：下面的 STR 记录就是整份 STRSEG）。 */
            for(int r=0;r<SYM.NRELOC;r++) if(SYM.RELOC[r].gname&&!strcmp(SYM.RELOC[r].gname,SYM.GLOBS[i].name)){
                char rsym[160];
                if(SYM.RELOC[r].stridx>=0) snprintf(rsym,sizeof rsym,"__str_%d",SYM.RELOC[r].stridx);
                else snprintf(rsym,sizeof rsym,"%s",SYM.RELOC[r].gsym?SYM.RELOC[r].gsym:"?");
                fprintf(out,"RELOC %d %s %d\n",SYM.RELOC[r].off,rsym,(int)SYM.RELOC[r].addend);
            }
        }
        for(int i=0;i<CG.NSTR;i++){
            fprintf(out,"STR %d ",CG.STRLEN[i]);
            for(int k=0;k<CG.STRLEN[i];k++) fprintf(out,"%02x",(unsigned char)CG.STRSEG[i][k]);
            fprintf(out,"\n");
        }
        for(int i=0;i<LINK.NALIAS;i++)
            fprintf(out,"ALIAS %s %s\n",LINK.ALIAS_NAMES[i],LINK.ALIAS_REAL[i]);
        for(int i=0;i<SYM.NFN;i++){
            /* A5a 闭包转发导出（2026-11-22）：导入函数（fbody==NULL）连同
             * 本单元函数一并导出——.trvo 链可传递，下游一次 -l 拿到完整闭包。
             * 若下游同时 -l 上游原件 → duplicate function 诚实报错（安全网）。
             * TRV_NO_FORWARD=1 恢复旧行为（平铺半闭包）。 */
            if(!symfn_has_fbody(i) && getenv("TRV_NO_FORWARD")) continue;
            fprintf(out,"FUNC %s %d%s%s\n",symfn_name(i),symfn_nparams(i),symfn_variadic(i)?" v":"",
                    symfn_is_static(i)?" static":"");   /* static 函数：导入端改名，不进全局命名空间 */
            for(int p=0;p<symfn_nparams(i);p++)
                fprintf(out,"PARAM %d %s %d %s\n",p,symfn_params(i)[p],
                        (int)strlen(symfn_ptypes(i)[p]),symfn_ptypes(i)[p]);   /* 同 GLOB：类型带长度前缀 */
            /* 该函数的汇编行：OUT 里从 "name:" 之后到下一个顶层标签之前 */
            int in_fn=0;
            char ebuf[2048];                 /* LINE 记录归一缓冲（见 tvo_export_line） */
            for(int k=0;k<CG.NREC;k++){
                char lbuf[2048];
                rec_text(rec_getv(k),lbuf,sizeof lbuf);
                const char*L=lbuf;
                size_t len=strlen(L);
                if(len>0&&L[len-1]==':'){
                    char tmp[128]; snprintf(tmp,sizeof(tmp),"%.*s",(int)(len-1),L);
                    /* 边界只认【函数名】标签；局部标签 _L* 照抄为 LINE */
                    int is_fn_boundary=0;
                    for(int q=0;q<SYM.NFN;q++) if(!strcmp(symfn_name(q),tmp)){is_fn_boundary=1;break;}
                    if(in_fn && is_fn_boundary) break;      /* 下一个函数开始 */
                    if(!in_fn && !strcmp(tmp,symfn_name(i))){ in_fn=1; continue; }
                    if(!in_fn) continue;
                    /* 函数体内局部标签：原样 LINE */
                }
                if(in_fn){ tvo_export_line(L,ebuf,sizeof ebuf); fprintf(out,"LINE %s\n",ebuf); }
            }
            fprintf(out,"ENDFUNC\n");
        }
        fprintf(out,"END\n");
        fclose(out);
        if(getenv("TRV_HIR_EXPR_STATS")) fprintf(stderr,"HIRSTATS ir=%ld total=%ld\n",TRV_HIR_FN_IR,TRV_HIR_FN_TOTAL);
        fprintf(stderr,"[cc.c] exported TRVO %s (fns=%d globs=%d strs=%d)\n",argv[2],SYM.NFN,SYM.NGLOB,CG.NSTR);
        return 0;
    }
    /* TRV2 默认输出（ADR-17 切默认，3b.2，2026-11-24）；TRV_FORMAT=1 显式回退
     * TRV1（ADR-17：TRV1 容器只读，不再加功能——编译器侧保留出口供差分对照）。 */
    if(ASM.OUT_FMT_TRV2){
        if(!prog){return 1;}
        int rc=write_trv2(argv[2],prog,n);
        if(rc==0)
            fprintf(stderr,"[cc.c] compiled %s: %d instructions -> %s (TRV2)\n",
                    argv[1],n,argv[2]);
        return rc;
    }
    /* 写 TRV1 */
    FILE*out=fopen(argv[2],"wb"); if(!out){perror("out");return 1;}
    fwrite("TRV1",1,4,out);
    put_u32(out,1); put_u32(out,n);
    {   /* 段数 = 字符串段 + 非零初始化的全局段 */
        int nseg=CG.NSTR;
        for(int i=0;i<SYM.NGLOB;i++){ Global*g=&SYM.GLOBS[i];
            int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
            if(nz) nseg++; }
        put_u32(out,nseg);
    }
    for(int i=0;i<n;i++) put_u32(out,PGW(i));
    /* 字符串段：每个地址一个 segment（起点 = 分配前的 STRBASE，不是当前值） */
    {
        int addr=CG.STRSEG_START;
        for(int i=0;i<CG.NSTR;i++){
            put_u32(out,addr); put_u32(out,CG.STRLEN[i]);
            fwrite(CG.STRSEG[i],1,CG.STRLEN[i],out);
            addr+=CG.STRLEN[i];
        }
    }
    /* 全局变量段（跳过全零：内存镜像天然为 0，省文件体积） */
    for(int i=0;i<SYM.NGLOB;i++){
        Global*g=&SYM.GLOBS[i];
        int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
        if(!nz) continue;
        put_u32(out,g->addr); put_u32(out,g->size);
        fwrite(g->data,1,(size_t)g->size,out);
    }
    fclose(out);
    if(getenv("TRV_HIR_EXPR_STATS"))
        fprintf(stderr,"HIRSTATS ir=%ld total=%ld\n",TRV_HIR_FN_IR,TRV_HIR_FN_TOTAL);
    fprintf(stderr,"[cc.c] compiled %s: %d instructions, %d strings, %d globals -> %s\n",argv[1],n,CG.NSTR,SYM.NGLOB,argv[2]);
    return 0;
}


