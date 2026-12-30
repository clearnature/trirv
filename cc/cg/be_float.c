// clang-format off
/* be_float.c probe */
#ifndef TRV_BE_FLOAT_UNITY
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wundefined-internal"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>
#include "be_shared.h"
#include "be_cg_types.h"
#include "trirv_isa.h"
#include "../ctx.h"
#include "../type.c"
#include "../hir.c"
#define TRV_BE_VIEW_NO_LINK 1
#define TRV_BE_VIEW_PROTOS_COMMON 1
#define TRV_BE_VIEW_PROTOS_RECORD 1
#define TRV_BE_VIEW_PROTOS_HIR 1
#include "be_standalone.h"
typedef struct { int line; int col; } SourceLoc;
static int trv_fparse_err;
static int (emit_frr)(const char*op,int fd,int fs1,int fs2);
static int (emit_flw)(const char*op,int fd,int base,int imm);
static int (emit_fsw)(const char*op,int fs,int base,int imm);
static int loc_has_col(SourceLoc loc);
static uint32_t rec_encode(long long r,int idx);
static void emit_branch(const char *op,int rs1,int rs2,const char *label);
static void emit_jal(int rd,const char *label);
static void emit_ri(const char *op,int rd,int rs1,long long imm);
static void emit_rr(const char *op,int rd,int rs1,int rs2);
static void lbl(const char *s);
static char *newlbl(const char *tag);
static int tacq(void);
static void load_imm128(int reg, tri_wide n);
static void rec_push(long long r);
static int rec_bpack(int b0,int b1);
static int rec_cpack(int c0,int f0,int f1);
static long long rec_pack_ts(int kind,int a,int b,int c,int ts);
static tri_wide s_half(void);
static tri_wide s_pow3(int k);
static tri_wide s_cast_narrow(Type*ctt,int from_float,tri_wide v);
static int s_static(Node*n,SVal*out);
static int s_ival(Node*n,Type*tgt,tri_wide*out,const char**why);
static int ty_has_ptr(Type *t);
static int type_is_float_t(Type *t);
#endif
/* ===================== B3-3a 浮点字面量 TF40 编码地基 =====================
 * ADR-01 v2（40-trit）如实记录（2026-12-29）：binary64 位模式 <2^64，而 40-trit 字
 * 上界 3^40 ≈ 1.22e19 < 2^64——TF40 raw 单字装不下全部 binary64 位模式，且 guest 侧
 * 没有 64 位容器（uint64_t 回绕）。浮点路径在 40-trit 目标上为已知受损项（宿主列
 * 宿主 uint64_t 仍可编码，但 3^40 装不下高位模式），待浮点负责人按 ADR-01 v2
 * 重推导（截断/双字/换基）。以下编码地基宿主侧保持原样，不做过半改。
 * binary64 位模式 → TF40 40-trit raw 的精确编码（round-to-nearest）。
 * 与 tinycc/tri-gen.c 的 tri_tf40_bin64_exact 同构、与 float/float.py 的
 * FloatFormat.encode 逐位对拍。全程整数运算（32-bit limb bignum），无 double/frexp/
 * log/pow——这是**自举硬约束**：cc.c 会被 trirv_cc 自身编译（std_lock），
 * 源码里一旦出现浮点字面量或浮点算术就触发 float_guard，自举即红。
 *
 * 为何输入是 binary64 位模式而非十进制文本：tri-gen 权威路径是 strtod → binary64 →
 * 编码。十进制精确值 1/10 与 binary64 近似 0.1（0x3FB999999999999A）编码差 1 ulp
 * （原型实测 0x…2A1 vs 权威 0x…2A2）。字面量文本先经宿主 strtod 得 binary64 位模式，
 * 再喂本函数——这一步在调用方（B3-3b 接词法层时）完成，本批只锁编码算法本身。
 *
 * 当前调用面只有 tf40_selftest 白盒探针（TRV_TF40ENC_SELFTEST）；不碰词法层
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
    if(i<0||i/32>=a->n) return 0;
    return (int)((a->w[i/32]/trv_pow2u(i%32))%2);
}
/* 正 N/D 四舍五入（半上），商预期 ≤ 3^29，返回 uint64。 */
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
/* TF40 档位常量：bias / max_exp（float/float.py TF40：1+10+29，ADR-01 v2）；3^29/3^39 由 trv_tf_p3 乘出 */
#define TRV_TF_BIAS_W   29524L
#define TRV_TF_MAXEXP_W 59048L                  /* 3^10-1（TF40，ADR-01 v2） */
static tri_uw trv_tf_p3(int n){ tri_uw r=1; while(n-->0) r*=3; return r; } /* n≥0 */
/* binary64 位模式 → TF40 raw（tri_uw 40-trit 字）。与权威逐位一致。
 * 入参是位模式，函数体内无浮点、无位运算——自举双锁（H+E）安全。
 * 位的拆解全部用除/取模：sign=u/2^63，exp=(u/2^52)%2^11，frac=u%2^52，隐式位=+2^52。 */
#ifndef __TRIRV__   /* 宿主专用：binary64 位模式 > 3^40−1，guest 词装不下；guest 走 declit→TF40 直路 */
static tri_uw trv_tf40_enc_bits(uint64_t u){
    uint64_t frac,m; int sign,exp,e2; long e3,k,E; tri_uw M,PM,PS,INF;
    sign=(int)(u/9223372036854775808ULL);                  /* 2^63 */
    exp=(int)((u/4503599627370496ULL)%2048);               /* (u/2^52) mod 2^11 */
    frac=u%4503599627370496ULL;                            /* u mod 2^52 */
    PM=trv_tf_p3(29); PS=trv_tf_p3(39); INF=(tri_uw)TRV_TF_MAXEXP_W*PM;  /* TF40：1+10+29 */
    if(exp==2047) return frac?(PS+INF+1):(sign?PS+INF:INF);       /* NaN / ±Inf */
    if(exp==0){m=frac;e2=-1074;} else {m=frac+4503599627370496ULL;e2=exp-1075;} /* 隐式位 2^52 */
    if(!m) return sign?PS:0;                                       /* ±0 */
    {   int bl=0; uint64_t t=m; while(t){bl++;t/=2;}
        e3=(long)((bl-1+e2)*6309/10000);                            /* log3 粗估 */
        while(trv_bin64_cmp_pow3(m,e2,e3)<0) e3--;                   /* 精确修正下界 */
        while(trv_bin64_cmp_pow3(m,e2,e3+1)>=0) e3++;
    }
    k=28-e3;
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

/* B3-3a 编码自检（TRV_TF40ENC_SELFTEST=1，只报不写产物、main 早期返回）：
 * 期望 raw 由 float/float.py 的 TF40.encode 离线逐位生成并固化（高低 64 位），
 * 覆盖 ±0/±1/常见十进制小数/大整数/π/e 等。证明 trv_tf40_enc_bits 与权威 oracle
 * 逐位一致；不依赖本函数自证（期望值来自独立 Python 模块）。 */
static int tf40_selftest(void){
    static const struct { uint64_t bits; uint64_t hi,lo; const char*nm; } C[]={
        {0x0000000000000000ULL,0ULL,0ULL,"0.0"},
        {0x8000000000000000ULL,0ULL,4052555153018976267ULL,"-0.0"},
        {0x3ff0000000000000ULL,0ULL,2026266138113260653ULL,"1.0"},
        {0xbff0000000000000ULL,0ULL,6078821291132236920ULL,"-1.0"},
        {0x3ff8000000000000ULL,0ULL,2026277576509488134ULL,"1.5"},
        {0xbff8000000000000ULL,0ULL,6078832729528464401ULL,"-1.5"},
        {0x4004000000000000ULL,0ULL,2026300453301943095ULL,"2.5"},
        {0x3fe0000000000000ULL,0ULL,2026208946132123251ULL,"0.5"},
        {0x3fb999999999999aULL,0ULL,2026099137528339438ULL,"0.1"},
        {0x400921fb54442d18ULL,0ULL,2026335848219208643ULL,"pi"},
        {0x4005bf0a8b145769ULL,0ULL,2026305446890029441ULL,"e"},
        {0x4024000000000000ULL,0ULL,2026405940733818748ULL,"10"},
        {0x4059000000000000ULL,0ULL,2026546025783913324ULL,"100"},
        {0x40f86a0000000000ULL,0ULL,2026968307143354522ULL,"1e5"},
        {0x3ee4f8b588e368f1ULL,0ULL,2025528852721322169ULL,"1e-5"},
        {0x405edd2f1a9fbe77ULL,0ULL,2026552650451121022ULL,"123.456"},
        {0x401c000000000000ULL,0ULL,2026365270880565484ULL,"7"},
        {0x4022000000000000ULL,0ULL,2026403398867990419ULL,"9"},
        {0x403b000000000000ULL,0ULL,2026472029245355302ULL,"27"},
        {0x3fe8000000000000ULL,0ULL,2026226103726464471ULL,"0.75"},
        {0x4202a05f20000000ULL,0ULL,2027681478868103352ULL,"1e10"},
        {0x3ddb7cdfd9d7bdbbULL,0ULL,2024825953329066211ULL,"1e-10"}
    };
    int bad=0,k,n=(int)(sizeof C/sizeof C[0]);
    for(k=0;k<n;k++){
        tri_uw got=trv_tf40_enc_bits(C[k].bits);
        tri_uw want=(tri_uw)C[k].hi*trv_pow2w(64)+(tri_uw)C[k].lo;   /* hi×2^64 + lo */
        if(got!=want){
            fprintf(stderr,"TF40ENC %s: got 0x%llx%016llx want 0x%llx%016llx\n",C[k].nm,
                    (unsigned long long)(got/trv_pow2w(64)),(unsigned long long)got,
                    (unsigned long long)C[k].hi,(unsigned long long)C[k].lo);
            bad++;
        }
    }
    fprintf(stderr,"TF40ENC_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

#endif /* __TRIRV__ */
/* ===== B4.5-0′（DEF-FPARSE-01）：浮点字面量 = 精确十进制→TF40 内核（与 guest strtod 同一份源码）=====
 * U1-1 的解析器是一份手写走位：uint64 累加器 + 80 limb 的 TriBn——第 20 位有效数字回绕、10^772 起装不下
 * （1e800 静默错编、1e20000 让编译器挂死）、尾数进位方向写反（值成 1/9）、没有值域检查、遇 C23 数字
 * 分隔符即停（1'000.5 编成 1.0）。2026-12-13 用户裁决升级为架构级重写：
 *   cc/declit.c 是唯一实现（七层；线性小商除法；尾部精确细化，没有位数上限；显式值域与指数检查），
 *   本文件与 libc-musl/musl/strtod.c 各自 #include 它——host/guest 同构。
 *   纪律见 docs/hard-gates.md G-FLOAT-PARSE，锁见 tests/cc_fparse_edge.py。
 * 这里只剩薄封装：内核给 (hi, lo) 两个 64 位半部，拼成 40-trit 字。 */
#include "../declit.c"
static tri_uw trv_dec_to_tf40(const char *s,int len){
    TrvDlOut out;
    trv_fparse_err=trv_declit(s,len,1,&out);       /* 字面量文本允许数字分隔符 ' */
    return (tri_uw)out.hi*trv_pow2w(64)+(tri_uw)out.lo;
}
/* B4.5-0′：字面量转换出内部错——响亮失败。正常输入到不了；到了就是内核缺陷，不得静默。 */
static void fparse_diag(SourceLoc loc,const char *lit,int len){
    if(loc_has_col(loc))
        cx_errorf("L%d:%d: error: floating constant '%.*s' cannot be converted to TF40"
                  " (trirv_declit internal error %d)\n",loc.line,loc.col,len,lit,trv_fparse_err);
    else
        cx_errorf("L%d: error: floating constant '%.*s' cannot be converted to TF40"
                  " (trirv_declit internal error %d)\n",loc.line,len,lit,trv_fparse_err);
}

/* TRV_F40PARSE_SELFTEST=1：十进制文本经 trv_dec_to_tf40 与精确判据 tests/_tf40_dec.py 的固化期望
 * 逐位对拍，拆 hi×2^64+lo。前 15 组是 U1-1 的常规形态；B4.5-0′ 追加进位 / 20 位 / 分隔符 / 大指数 /
 * 值域两端 / 百位数字，以及尾部精确细化（超过 1000 位有效数字）与符号的现场构造用例。 */
static int tfparse_selftest(void){
    static const struct { const char*s; uint64_t hi,lo; } C[]={
        {"1.5",0ULL,2026277576509488134ULL},
        {"0.5",0ULL,2026208946132123251ULL},
        {"1.0",0ULL,2026266138113260653ULL},
        {"1.",0ULL,2026266138113260653ULL},
        {"2.5",0ULL,2026300453301943095ULL},
        {"0.1",0ULL,2026099137528339438ULL},
        {"1e5",0ULL,2026968307143354522ULL},
        {"1.5e-3",0ULL,2025856494829165894ULL},
        {"3.141592653589793",0ULL,2026335848219208643ULL},
        {"100.0",0ULL,2026546025783913324ULL},
        {"0.75",0ULL,2026226103726464471ULL},
        {"1e-5",0ULL,2025528852721322169ULL},
        {"1e10",0ULL,2027681478868103352ULL},
        {"123.456",0ULL,2026552650451121022ULL},
        {"0.0",0ULL,0ULL},
        {"68630377364882.6",0ULL,2028256419056842260ULL},          /* 3^29-0.4：进位到 3^29 */
        {"98765432109876543210.0",0ULL,2029119054987773981ULL},    /* 20 位有效数字 */
        {"1'000.5",0ULL,2026686440335133795ULL},                   /* 数字分隔符 */
        {"1e800",0ULL,2141318376313298068ULL},                     /* 大指数（TF40 阶码域内，有限） */
        {"1e14087",0ULL,4052486522641611384ULL},                   /* 上溢 → +Inf */
        {"1e-14087",0ULL,0ULL},                                    /* 下溢 → +0 */
        {"-0.0",0ULL,4052555153018976267ULL},                      /* 负零：符号 trit */
        {"3.1415926535897932384626433832795028841971693993751058209749445923078164062862089986280348253421170679",
         0ULL,2026335848219208643ULL}                              /* π 的 100 位 = π 的 16 位 */
    };
    int bad=0,k,n=(int)(sizeof C/sizeof C[0]);
    for(k=0;k<n;k++){
        tri_uw want=(tri_uw)C[k].hi*trv_pow2w(64)+(tri_uw)C[k].lo;
        tri_uw got=trv_dec_to_tf40(C[k].s,(int)strlen(C[k].s));
        if(got!=want){
            bad++; fprintf(stderr,"F40PARSE %s: got %llu:%llu want %llu:%llu\n",C[k].s,
                (unsigned long long)(got/trv_pow2w(64)),(unsigned long long)got,
                (unsigned long long)(want/trv_pow2w(64)),(unsigned long long)want);
        }
    }
    {   /* B4.5-0′：尾部精确细化——前 1000 位进大数，其余逐位比对（期望 = 同值的短写法） */
        static char big[1600];
        tri_uw one,want_up,want_dn; int i;
        one=trv_dec_to_tf40("1.0",3); want_up=trv_dec_to_tf40("68630377364882.6",16); want_dn=trv_dec_to_tf40("68630377364882.4",16);
        for(i=0;i<1520;i++) big[i]='0';
        big[0]='1'; big[1]='.'; big[1502]='1'; big[1503]=0;      /* 1.000…0001（1502 位有效数字）→ 舍到 1.0 */
        if(trv_dec_to_tf40(big,1503)!=one||trv_fparse_err){ bad++; fprintf(stderr,"F40PARSE 尾部 1.000…0001\n"); }
        for(i=0;i<1520;i++) big[i]='0';
        memcpy(big,"68630377364882.5",16); big[1519]=0;             /* 平局 + 1500 个 0：平局即升 */
        if(trv_dec_to_tf40(big,1519)!=want_up||trv_fparse_err){ bad++; fprintf(stderr,"F40PARSE 尾部 平局+零\n"); }
        big[1518]='1';                                             /* 平局 + ε：升 */
        if(trv_dec_to_tf40(big,1519)!=want_up||trv_fparse_err){ bad++; fprintf(stderr,"F40PARSE 尾部 平局+ε\n"); }
        memcpy(big,"68630377364882.4",16);                          /* 中点 − ε：不升 */
        for(i=16;i<1519;i++) big[i]='9';
        if(trv_dec_to_tf40(big,1519)!=want_dn||trv_fparse_err){ bad++; fprintf(stderr,"F40PARSE 尾部 中点−ε\n"); }
        n+=4;
    }
    fprintf(stderr,"F40PARSE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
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
 * （op=21 且 f2=1 的 TF40 档，排除 .S 档 f2=0）；rd 整数 0..31、fs 必须 fval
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

/* U3：整数寄存器 v 与 TF40 raw 的双向转换，结果落 TPOOL[d0]（维持求值不变量）。
 * 浮点值的运行时载体始终是整数寄存器里的 TF40 raw，freg 只在指令瞬间借用：
 *   to_float=1 (i2f)：v 是普通整数 → FCVT.F(rd=freg, rs1=v) → FSW → LW 回 TPOOL[d0]（raw）
 *   to_float=0 (f2i)：v 是 TF40 raw → FLW 进 freg → FCVT.W.T(rd=整数, rs1=freg) → TPOOL[d0]（整数，向零截断）
 * 方向由 emit_fcvt_v 按 ITAB funct 硬校验；逆方向传入即 return -1。 */
static int emit_fcvt_raw(int v,int to_float,int d0){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F conversion without raw-move slot\n"); exit(2); }
    int d=CG.TPOOL[d0];
    int ff=facq();
    if(ff<0){ fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F conversion > %d)\n",TRV_FVAL_CAP); exit(2); }
    int so=CG.FSPILL_OFF + (ff-TRV_FVAL_BASE)*8;
    if(to_float){
        /* i2f：整数 v → FCVT.F → freg；再 FSW/LW 回整数寄存器（TF40 raw） */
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

/* B4-c：TF40 精确取负 = 翻转符号 trit。raw = s*3^39 + rest（rest < 3^39），
 * 故 raw<P_SIGN → +P_SIGN，否则 -P_SIGN。整数 SUB(0,raw) / -raw 都不对：
 * FSUB(0,a) 把 +0 变 +0，得不到 -0。P_SIGN 常量用编译期乘法链避免 ULL 溢出。 */
#define TF40_PSIGN ((tri_wide)1*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3)
static int emit_fneg_raw(int v,int d0){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F neg without raw-move slot\n"); exit(2); }
    int t=tacq();                         /* TPOOL[d0]：P_SIGN 常量槽 */
    load_imm128(t, TF40_PSIGN);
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
 * 此前 init_encode 没有浮点概念：纯 N_NUM 把 TF40 raw 当整数原样写（正字面量碰巧对）；
 * 一元负按整数取负再编码（`double g=-3.0;` 得 0、`double g=-1e-14131;` 丢负号）；
 * 整数字面量给浮点目标不换算（`double g=3;` 得 0）；其余经 s_static 的整数算术把 raw 当整数
 * 运算（`double g=1.0-4.0;` 得垃圾、`int g=(int)3.9;` 得 raw 当整数）。运行期路径
 * （gen_init_at → emit_fcvt_raw → VM 的 FCVT）一直是对的，只有静态存储期这一条路错。
 *
 * 两条换算与 float/float.h 的运行期实现逐位同算法——tf_from_i128 / tf_to_i128_trunc：
 * 全程只用乘 / 除 / 取模 / 加减 / 比较，中间值不越 3^29 与 40-trit 有符号范围，宿主 __int128
 * 与 guest 40-trit long 同结果。三列互证见 tests/cc_fstatic_init.py 的 C 段
 * （静态初值 = 运行期同值 = 十进制判据）。
 *   范围外：浮点 → 整数的有限值越出 40-trit 有符号范围时，C 是未定义行为，运行期给的是回绕值
 *   （实测 `int x=(int)1e22;` 得 1137061880347498661358）；编译期不复现垃圾，响亮拒绝。
 *   Inf / NaN → 0，与运行期一致。
 *   _Bool ← 浮点按 C 语义：值 ≠ 0 即 1（±Inf 也是 1）。运行期今天是「截断后非零」
 *   （`(_Bool)0.5` 得 0，DEF-F2BOOL-CAST-01），那一半归 B4.5-c。
 * 折叠不了的——浮点算术 / 比较 / 调用，以及含浮点字面量的整数算术组合（`3*(int)2.0`）——
 * 同样响亮拒绝，不再静默出值；完整的编译期浮点折叠归 N-M4-1。
 * 一元负 = 翻转符号 trit（同 emit_fneg_raw）：整数取负不适用于 ±0，得不到 −0。 */
#define FSI_WHY_NC    "不是常量表达式"
#define FSI_WHY_FOLD  "浮点常量表达式无法在编译期折叠——编译期浮点算术 / 比较折叠归 N-M4-1"
#define FSI_WHY_RANGE "浮点常量转整数超出 40-trit 有符号范围（C 未定义行为；运行期得到的是回绕值）"

/* 浮点字面量节点：词法层在 s 上挂 TRV_FLT_MARK，numw 是 TF40 raw */
static int is_flit(Node*n){ return n&&n->k==N_NUM&&n->s&&!strcmp(n->s,TRV_FLT_MARK); }
/* 子树里有没有浮点字面量：整数目标的初值据此决定走不走换算 */
static int fnum_in(Node*n){
    if(!n) return 0;
    if(is_flit(n)) return 1;
    return fnum_in(n->e)||fnum_in(n->l)||fnum_in(n->r)||fnum_in(n->cond)||fnum_in(n->then)||fnum_in(n->els);
}
/* 整数 → TF40 raw（同 tf_from_i128）。e = 使 x ≥ 3^e 的最大值；e ≤ 28 时尾数 M = x·3^(28−e)
 * 精确，否则 M = x / 3^(e−28)，2r ≥ 除数进位（最近舍入、半升）；M 到 3^29 则 M/3、e 加一
 * （x = 3^(e+1)−1 会进上来）。零带符号。 */
static tri_wide tf_raw_from_int(tri_wide a){
    tri_wide x=a<0?-a:a, p=1, m3=1, d3=1, M, r, P29=s_pow3(29);
    int e=0, i;
    if(!x) return a<0?TF40_PSIGN:0;
    while(x>=p*3){ p*=3; e++; }
    if(e<=28){ for(i=e;i<28;i++) m3*=3; M=x*m3; }
    else { for(i=28;i<e;i++) d3*=3; M=x/d3; r=x%d3; if(2*r>=d3) M+=1; }
    if(M>=P29){ M/=3; e+=1; }
    return (a<0?TF40_PSIGN:0)+(tri_wide)(e+TRV_TF_BIAS_W)*P29+M;
}
/* TF40 raw → 向零截断的整数（同 tf_to_i128_trunc）。阶码 59048 是 ±Inf / NaN，得 0。
 * 小数点左侧有 e3 位就把尾数乘 3 e3 次；每次乘之前先判会不会越出 40-trit 有符号范围——
 * 越了是 C 的未定义行为，*ok=0 交给调用方响亮拒绝。e3 < 0 且 −e3 ≥ 29 时商必为 0。 */
static tri_wide tf_int_from_raw(tri_wide raw,int*ok){
    tri_wide neg=raw>=TF40_PSIGN, r=neg?raw-TF40_PSIGN:raw, P29=s_pow3(29);
    tri_wide E=r/P29, M=r-E*P29, x, d3, lim=s_half()/3;
    long e3; int i;
    *ok=1;
    if(E>=TRV_TF_MAXEXP_W) return 0;   /* 59048 = ±Inf/NaN */
    if(E==0&&M==0) return 0;
    e3=(long)E-TRV_TF_BIAS_W-28;
    if(e3>=0){ x=M; for(i=0;i<e3;i++){ if(x>lim){ *ok=0; return 0; } x*=3; } }
    else { if(-e3>=29) return 0; d3=1; for(i=0;i<-e3;i++) d3*=3; x=M/d3; }
    return neg?-x:x;
}
/* 值 = TF40 raw。接受：浮点字面量、一元 ±、浮点类型之间的 cast、三目（条件是整数常量）、
 * 任意整数常量表达式（先折成整数再换算）。
 * 三目按结构取选中的一臂再换算，不看这个节点自己的类型：expr_type_calc 没有 N_IF 分支，
 * 条件表达式现在一律落默认的 int（两臂都是浮点也是；DEF-COND-TYPE-01，另批修）。 */
static int s_fval(Node*n,tri_wide*out,const char**why){
    Type*et=expr_type_adt(n);
    if(n->k==N_IF){ tri_wide c; if(!s_ival(n->cond,NULL,&c,why)) return 0; return s_fval(c?n->then:n->els,out,why); }
    if(!(et&&type_is_float_t(et))){              /* 整数类型的表达式 → 整数 → TF40 */
        if(!s_ival(n,NULL,out,why)) return 0;
        *out=tf_raw_from_int(*out); return 1;
    }
    if(is_flit(n)){ *out=n->numw; return 1; }
    if(n->k==N_UN&&n->s&&n->e){
        if(!strcmp(n->s,"+")) return s_fval(n->e,out,why);
        if(!strcmp(n->s,"-")){
            if(!s_fval(n->e,out,why)) return 0;
            *out=(*out<TF40_PSIGN)?*out+TF40_PSIGN:*out-TF40_PSIGN; return 1;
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
            *out=!(rv==0||rv==TF40_PSIGN); return 1;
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

/* B4-d：浮点 ++/-- 的 ±1.0 步长。整数路径 inc_step_add 的 ADDI 1 对 TF40 raw
 * 是错编（raw(1.0)=492382671561522338679 ≠ 1）——旧值经 FLW 进 freg，FADD/FSUB
 * 步长后 FSW 写回，旧值/新值都落整数寄存器。dec=1 时步长取负（FSUB 用正步长
 * 等价）。返回新值所在寄存器（CG.TPOOL[d0]）。 */
static int emit_fincdec(int oldv,int d0,int dec){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F incdec without raw-move slot\n"); exit(2); }
    int fa=facq(), fb=facq();
    if(fa<0||fb<0){ fprintf(stderr,"UNSUPPORTED: freg pool exhausted\n"); exit(2); }
    int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*8;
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
 *（TF40 raw=0 唯一对应 +0.0、raw=P_SIGN 唯一对应 -0.0，FEQ 走 VM tf_cmp
 * 真 TF40 语义）。ARCH-TRAMPO 跳板已兜底 imm13，不再做整数 SLTU 收缩。
 * 关系比较不走这里，仍走 B4-a 的 emit_fcmp_v。 */
static int emit_ftruth(int v,int d0){
    /* B4-c: 浮点真值转换（FEQ(a,+0.0) 取反） */
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F truth without raw-move slot\n"); exit(2); }
    int fa=facq(), fz=facq();
    if(fa<0||fz<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F truth > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*8;          /* fa/fz 先后共用同一搬运槽 */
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
