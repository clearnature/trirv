// clang-format off
/* be_asm.c — SPLIT-CC SPLIT-2b：be_triv 汇编器/标签段（原 cc/cc.c:17527–18019 逐字迁出）。
 * 按物理连续区间独立成文件、原位单次 include：预处理后 token 顺序与原 cc/cc.c 等价。 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wide.h"
#include "arena.h"
#include "type.h"
#include "trirv_isa.h"
#ifdef TRV_BE_ASM_OBJ_UNITY
#else
#define TRV_BE_VIEW_NO_LINK 1
#include "be_asm_obj_view.h"
extern int atom_hash_clear(void);
extern int atom_intern(const char*s);
extern const char* atom_name(int id);
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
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
/* W4.1d B-5 Phase Arena · P_LABEL（2026-12-24）：标签表块从池里取。合格对象 = 固定大小（729 项/块）、
 * 无单个早释放、无 realloc（docs/arch/w41d-object-lifecycle.md §1）。池在 reloc_resolve(1) 之后、
 * write 之前 reset（main 里内联调用，不新增函数符号——自举堆对新增函数符号敏感）：find_label 是
 * lt_at 的最后一个读者，write_trv2 不引用标签表。arena_reset 留首块、其余块进复用链，不归还 libc
 * （基线下这些块本就活到进程尾，驻留量不变）。块长 = 恰一个标签块：请求尺寸与原 malloc 同级，
 * 不制造更大的整块请求（G-ALLOC-CLIFF）。 */
static Arena PA_LABEL;
#define LT_PA_CHUNK (sizeof(Label)*LT_SLOTS)
static Label*lt_at(int t,int i){
    int c=(unsigned)(i)/LT_SLOTS;
    while(c>=LT_N[t]){
        if(c>=LT_MAXC){ fprintf(stderr,"[asm] 标签表块数超限（表 %d，块 %d）\n",t,c); exit(3); }
        if(PA_LABEL.chunk==0) arena_init(&PA_LABEL,LT_PA_CHUNK);   /* 全零 Arena 首次使用时定块长 */
        LT_BLK[t][LT_N[t]]=arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS);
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
     * （查表只在汇编期，且结果与表大小无关）。
     * 2026-12-24 W4.1c-1：负载阈值放宽到 0.75（3/4）——自举 NLAB=23,150 刚过
     * 0.7×32,768=22,937 被迫扩到 65,536 槽；0.75 保持 32,768 槽（省 294,912 live），
     * 同阈值下一档扩容仍为 1.5× 空间，无边界抖动（查表探针均值可接受）。 */
    int cap=16; while((long long)cap*3 < (long long)n*4) cap*=2;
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
    if((long long)(i+1)*4 > (long long)h->cap*3){ lh_build(h,t,i+1); return; }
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
            if(par){ char*rp=strchr(par+1,')'); *par=0; imm=atol(ops[1]);
                     if(rp)*rp=0; rs1=reg_ck(par+1,op); if(rp)*rp=')'; *par='('; rpar=1; }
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
            if(par){ char*rp=strchr(par+1,')'); *par=0; imm=atol(ops[1]);
                     if(rp)*rp=0; rs1=reg_ck(par+1,op); if(rp)*rp=')'; *par='('; rpar=1; }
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
#pragma GCC diagnostic pop
// clang-format on
