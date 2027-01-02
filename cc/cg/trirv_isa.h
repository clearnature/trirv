// clang-format off
/* trirv_isa.h — SPLIT-CC SPLIT-2b：ISA/编码前缀（原 cc/cc.c:35–482 逐字迁出）。
 * 顶部单次 include；unity 共享 static ASM/表/编码 helper，独立编译经此头自洽。 */
#ifndef TRV_TRIRV_ISA_H
#define TRV_TRIRV_ISA_H
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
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
    /* ADR-64：非法 CSR 地址（原始域外 / ECC 拓扑冗余区）。计数轮/弛豫预演轮
     * 返回 0 维持槽位推算；ASM_FINAL 轮记账，编码轮末硬失败（rc=3）。 */
    int NBADCSR;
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
        int nc=ASM.CAPRLX?ASM.CAPRLX*3/2:256; int *ni=realloc(ASM.RLX_IDX,(size_t)nc*sizeof(int));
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
    /* D-03/G-06 opt-in：TRV_PACK12 要求流由 12-tryte 包组成。仅 PACK12 时
     * 关闭 TC（纯 TI 包，尾部补 NOP 到 3 条 TI/包）；PACK12+COMPACT 时允许
     * TC 发射，由 write_trv2 按 4 TC / 3 TI 纯包分组成混合流。 */
    if(ASM.COMPACT_MODE<0) ASM.COMPACT_MODE=getenv("TRV_COMPACT")?1:0;
    if(getenv("TRV_PACK12") && !ASM.COMPACT_MODE) return 0;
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
       （vm/c/vm.c:1939）。此前只有豁免没有表项——手写 AUIPC 被 find_inst 硬失败。
       注意它**不是** LUI 的别名：LUI 取 imm 做常数，AUIPC 加的是当前 PC。
       opcode 8 写字面量：`O_AUIPC` 属 L7 已退役宏（孤儿宏名单），不得为整齐新增宏——
       同 `TPACK/TUNPACK` 的 opcode 12 处理。 */
    {"AUIPC",8,0,0,3},
    /* A 扩展（02a）：{18,0,0}=LRW、{18,0,1}=SCW、{18,1,0..6}=AMO*（对齐
       isa/isa.py:158 与 vm/c/vm.c:257）。fmt=0 但**不走通用 R 型语法**：
       地址寄存器在括号里（详见 asm_line 的 O_ATOMIC 分支）。 */
    {"LRW",O_ATOMIC,0,0,0},{"SCW",O_ATOMIC,0,1,0},
    {"AMOADD",O_ATOMIC,1,0,0},{"AMOSWAP",O_ATOMIC,1,1,0},{"AMOAND",O_ATOMIC,1,2,0},
    {"AMOOR",O_ATOMIC,1,3,0},{"AMOXOR",O_ATOMIC,1,4,0},
    {"AMOMIN",O_ATOMIC,1,5,0},{"AMOMAX",O_ATOMIC,1,6,0},
    {"AMOMINU",O_ATOMIC,1,7,0},{"AMOMAXU",O_ATOMIC,1,8,0},
    /* F 算术 + 比较（FIX-ISA-PORT-02b）：**16 个汇编名**。基名 = TF40（funct2=1），`.S` = TF20（funct2=0）。
       口径 = isa/isa.py:163-172 与 vm/c/vm.c:263-272，逐条对齐；
       访存/转换（FLW/FSW/FCVT）属 02c，不在本批。
       freg 是独立寄存器文件（vm/c/vm.c:365），操作数名由 freg_ck 校验。 */
    {"FADD",19,0,1,0},{"FSUB",19,1,1,0},{"FMUL",19,2,1,0},{"FDIV",19,3,1,0},{"FSQRT",19,4,1,0},
    {"FADD.S",19,0,0,0},{"FSUB.S",19,1,0,0},{"FMUL.S",19,2,0,0},{"FDIV.S",19,3,0,0},
    {"FSQRT.S",19,4,0,0},
    {"FEQ",21,0,1,0},{"FLT",21,1,1,0},{"FLE",21,2,1,0},
    {"FEQ.S",21,0,0,0},{"FLT.S",21,1,0,0},{"FLE.S",21,2,0,0},
    /* F 访存与转换（FIX-ISA-PORT-02c）：4 + 3。**档位编进 funct**（I/S 型的 funct2 是立即数
       的一部分，塞不进档位）：FLW 1/0（TF40/TF20）、FSW 3/2，FCVT.W 5、FCVT.F 7、FCVT.W.T 8。
       口径 = isa/isa.py:169-178 与 vm/c/vm.c:267-272。 */
    {"FLW",20,1,0,1},{"FLW.S",20,0,0,1},{"FSW",20,3,0,2},{"FSW.S",20,2,0,2},
    {"FCVT.W",20,5,0,0},{"FCVT.F",20,7,0,0},{"FCVT.W.T",20,8,0,0},
    /* ADR-63 长指令 FMA（opcode 26/class 0，40 trit=双 20-trit 槽）：fmt=6；
       fu=var(0..3)、f2=prec(0=TF20,1=TF40)。C 源码 codegen 不发射 FMA；对象输入
       的 .trvo LINE 由 asm_long_parse() 解析为低/高两槽。 */
    {"FMADD.TF20",26,0,0,6},{"FMADD.TF40",26,0,1,6},
    {"FMSUB.TF20",26,1,0,6},{"FMSUB.TF40",26,1,1,6},
    {"FNMSUB.TF20",26,2,0,6},{"FNMSUB.TF40",26,2,1,6},
    {"FNMADD.TF20",26,3,0,6},{"FNMADD.TF40",26,3,1,6},

    /* SEQ/SNE 已删（2026-12-10 LOCK-ITAB-01）：编码 {11,funct=3,f2=0/1} 在 VM 解码表
       （vm/c/vm.c opcode 11 只有 funct 0/1/2）里**不存在**，属「编得出、跑不出」的死条目。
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
       编码对齐 vm/c/vm.c:247-249 的 {op,funct,funct2}。 */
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
 * 理由不是洁癖：VM 里 freg 是独立的寄存器文件（vm/c/vm.c:365 的 freg[32]），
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
/* ADR-64：CSR 地址的 4320D 拓扑域（与 isa/isa.py 的 csr_topology_ok 同口径）。
 * 原始域 2×3^7=4374=6×729（6 轴×T⁶）；每轴 6!=720 个有效信息轨道，
 * 轴内偏移 720..728 共 9 个、6×9=54 个 ECC 拓扑冗余（|(C₃)³⋊C₂|）。
 * 有效地址 6×720=4320；标准 RISC-V CSR 编号 0..4095 不落空洞。 */
#define TRI_CSR_AXIS_SPAN 729
#define TRI_CSR_VALID_PER_AXIS 720
#define TRI_CSR_RAW_SPACE 4374
static int csr_topology_ok(long csr){
    return csr>=0 && csr<TRI_CSR_RAW_SPACE && (csr%TRI_CSR_AXIS_SPAN)<TRI_CSR_VALID_PER_AXIS;
}
/* ADR-63 长指令（opcode 26/class 0 FMA）：仅供 .trvo/文本对象输入的汇编直写通道。
 * 返回 1=成功写 lo/hi；0=非长指令；-1=识别到 FMA 行但语法/寄存器/rm 非法。
 * 低半字：op(26)+class(0)+rd/rs1/rs2+rs3 低 2 trit；高半字：rs3 高 2 trit+
 * var(2)+rm(2)+prec(1)+reserved(13=0)。与 isa.py 的 40-trit 排布逐位一致。 */
static int asm_long_is(const char *line){
    while(*line==' '||*line=='\t') line++;
    char op[32];
    if(sscanf(line,"%31s",op)!=1) return 0;
    const InstDef*d=find_inst(op);
    return d && d->fmt==6;
}
static int asm_long_parse(const char*line,uint32_t*lo,uint32_t*hi){
    while(*line==' '||*line=='\t') line++;
    char op[32];
    if(sscanf(line,"%31s",op)!=1) return 0;
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=6) return 0;
    const char*p=line+strlen(op);
    while(*p==' '||*p=='\t') p++;
    char ops[5][64]; int no=0;
    while(*p){
        while(*p==' '||*p=='\t') p++;
        if(!*p) break;
        if(no>=5){
            if(ASM.ASM_FINAL) fprintf(stderr,"[asm] %s 操作数过多（line: %s）\n",op,line);
            return -1;
        }
        int k=0;
        while(*p && *p!=',' && k<63) ops[no][k++]=*p++;
        while(k>0 && (ops[no][k-1]==' '||ops[no][k-1]=='\t')) k--;
        ops[no][k]=0;
        if(k==0){
            if(ASM.ASM_FINAL) fprintf(stderr,"[asm] %s 空操作数（line: %s）\n",op,line);
            return -1;
        }
        no++;
        while(*p==' '||*p=='\t') p++;
        if(*p==','){ p++; continue; }
        if(*p){
            if(ASM.ASM_FINAL) fprintf(stderr,"[asm] %s 操作数后有多余内容（line: %s）\n",op,line);
            return -1;
        }
    }
    if(no<4||no>5){
        if(ASM.ASM_FINAL)
            fprintf(stderr,"[asm] %s 需要 4 个 freg 和可选 rm（实得 %d，line: %s）\n",op,no,line);
        return -1;
    }
    int rd=freg_ck(ops[0],op), rs1=freg_ck(ops[1],op);
    int rs2=freg_ck(ops[2],op), rs3=freg_ck(ops[3],op);
    if(rd<0||rs1<0||rs2<0||rs3<0) return -1;
    int rm=0;
    if(no==5){
        char low[32]; int k=0;
        while(ops[4][k] && k<31){ low[k]=(char)tolower((unsigned char)ops[4][k]); k++; }
        low[k]=0;
        if(!strcmp(low,"rne")) rm=0;
        else if(!strcmp(low,"rtz")) rm=1;
        else if(!strcmp(low,"rdn")) rm=2;
        else if(!strcmp(low,"rup")) rm=3;
        else if(!strcmp(low,"rmm")) rm=4;
        else {
            int v=0, nd=0, ok=1;
            const char *q=low;
            while(*q){
                if(*q<'0'||*q>'9'){ ok=0; break; }
                v=v*10+(*q-'0');
                if(v>4){ ok=0; break; }
                q++; nd++;
            }
            if(!ok || nd==0){
                if(ASM.ASM_FINAL) fprintf(stderr,"[asm] %s 非法 rm=%s（line: %s）\n",op,ops[4],line);
                return -1;
            }
            rm=v;
        }
    }
    *lo = 26u + (uint32_t)rd*729u + (uint32_t)rs1*59049u
              + (uint32_t)rs2*4782969u + (uint32_t)(rs3%9)*387420489u;
    *hi = (uint32_t)(rs3/9) + (uint32_t)d->fu*9u + (uint32_t)rm*81u + (uint32_t)d->f2*729u;
    return 1;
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


#pragma GCC diagnostic pop
#endif /* TRV_TRIRV_ISA_H */
// clang-format on
