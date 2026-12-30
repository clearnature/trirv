/* ============================================================================
 * trv_declit.c —— 十进制文本 → TF40 raw 的精确内核（B4.5-0′，DEF-FPARSE-01，2026-12-13）
 *
 * 一份源码，两处包含（host/guest 同构，docs/hard-gates.md G-FLOAT-PARSE 第 7 条）：
 *   cc/cc.c                    #include "declit.c"           编译器的浮点字面量
 *   libc-musl/musl/strtod.c  #include "../../cc/declit.c"  guest 的 strtod / atof
 * 此前是两份互不相干的手写实现：编译器侧 = uint64 累加器 + 80 limb 的 TriBn（第 20 位回绕、
 * 10^772 起装不下、进位写反、无值域检查、遇 ' 即停），libc 侧 = base-10^16 的 96 位十进制大数
 * + 有损 sticky 走位（恰 20 位有效数字小 10 倍、超限后平局舍错、大指数慢到 VM 触顶）；
 * 测试里的三份 Fraction「oracle」又是编译器侧的转写，与实现同错。
 *
 * 纪律（G-FLOAT-PARSE）：
 *   1. 有效数字逐位进大数（trv_dl_mul_small ×10 + trv_dl_add_small），不用定宽整数累加；
 *   2. 不用宿主 double / strtod / binary64 位模式作中间件；
 *   3. 十进制幂只以精确整数（num/den 有理数对）参与运算，全程无有损步；
 *   4. limb 存储由调用方按需提供：常用档 128 limb；|十进制指数| 很大时才进大数档
 *      （trv_declit_big 的局部数组，只在那次调用的栈上存在，不碰堆）；
 *   5. 显式值域检查：上溢 → ±Inf、下溢 → ±0；
 *   6. 显式指数检查（E ≥ 59048 / E ≤ 0），不靠容量溢出触发；容量与循环越界返回内部错；
 *   7. 无位运算、无浮点类型、无 2^64 以上的整数字面量、不依赖任何头文件或库函数
 *      ——编译器自举子集（ADR-50 零浮点锁、位运算锁）与 tri-tcc 前端都吃得下。
 *
 * 七层（每层可单独测）：
 *   层 1  trv_dl_scan     文本 → 符号 / 有效数字个数 n / 十进制指数 / 尾部位置 / 消费长度
 *   层 2  （scan 内）     前 K 位有效数字 → 大数 M（M = M×10 + d）
 *   层 3  trv_dl_e10      E10 = 指数 − 小数位数（相对前缀 M：再 + n − K）
 *   层 4  trv_declit      mag = E10 + K ≥ 14100 → ±Inf；≤ −14130 → ±0
 *   层 5  trv_dl_compute  M × 10^E10（E10 ≥ 0）或 den = 10^|E10|（E10 < 0）
 *   层 6  trv_dl_compute  归一化到 [3^28, 3^29)，取尾数，精确舍入（trv_dl_tail_cmp）
 *   层 7  trv_dl_pack     raw = q + E×3^29（取负 + 3^39）
 *
 * 约定：值 = q × 3^(E − 29524 − 28)。归一化中间量 r = num/den ∈ [3^28, 3^29)，值 = r × 3^(−x)，
 *       E = 29524 + 28 − x；尾数舍入顶到 3^29 即 x 减一（3^29 = 3^28 × 3）。
 * 舍入 = TF40 的 round-to-nearest 半升，平局即升（float/float.py:239 的 2r ≥ den、
 *       TERNARY_FLOAT_PROPOSAL §6.3「三进制 round-to-nearest…不照搬 IEEE」）——字面量与算术
 *       同一条规则。TRV_DL_TIE_UP = 0 改为平局向零，仅供同构锁的变异自证用。
 *
 * 任意长度精确，没有位数上限：前 K = TRV_DL_KMAX 位有效数字进大数，其余是「尾部」。
 * 设完整数字串 = M×10^extra + T，则 r_t = num/den + (T/10^extra)×num/(den×M)。
 * 2·rem 与 den 不相等且余数在中点下方时，尾部只有 T/10^extra 越过门槛
 *   c = (den − 2·rem)×M / (2·num)
 * 才改变结果；此时从尾部第一个非零数字起逐位比对 c 的十进制展开，精确到平局。
 * 前提：尾部对 r 的贡献 num/(den×M) = r/M 必须 < 1/2，即 M > 2×3^29——进大数的有效数字
 *       至少 18 位（TRV_DL_KMIN）。默认 1000 位远在安全线内；白盒钩子调小也不得低于它。
 *
 * 性能：除法用小商除法 trv_dl_divmod（商 < 2^64，线性代价），不做逐位长除——
 *       4.7 万位的数逐位长除是上亿次 limb 运算，guest VM 跑不动。
 *
 * 窗口路径（层 5′，TRV_DL_WINDOW）：精确路径建数是 O(指数²) 的 limb 运算——值域顶部的字面量
 *   （如 1e14086）在 guest 上要 6000 万步，超过 VM 的默认步数预算（5000 万，vm/vm.c）。
 *   同一条算法、同一批原语，把 num/den 截成 TRV_DL_WIN 个 limb 的窗口先跑一遍：窗口模式
 *   （TrvDlBig.drop）下乘法溢出不再报错而是丢掉最低 limb，并显式维护误差界——
 *   真值 ∈ [M, M + err)×2^(32·sh)。收尾时只有当「真值区间整体落在同一个舍入格内」才出结果；
 *   否则（平局及其邻域、两边尺度差出预期）返回 TRV_DL_ERR_UNC，落回精确路径。
 *   快速路径不产生近似值：它给出的每个数都等于精确路径给出的数。有尾部（n > k）的不走它。
 * ============================================================================ */
#ifndef TRV_DECLIT_INCLUDED
#define TRV_DECLIT_INCLUDED

#ifndef TRV_DL_TIE_UP
#define TRV_DL_TIE_UP 1
#endif
#ifndef TRV_DL_WINDOW
#define TRV_DL_WINDOW 1                            /* 窗口路径开关（guest divmod 泛化后同款可用）*/                            /* 窗口路径的默认开关；0 = 关闭（同构对拍用）*/
#endif
/* 双宽度条件编译（2026-12-29，guest 40-trit 字回绕修复）：
 *   host：limb 基 2^32，limb×f+carry ≈ 2^64，trv_dl_u64（真 64 位）精确；
 *   guest：trv_dl_u64 是 40-trit 字（值域 < 3^40 ≈ 1.216e19 < 2^64），基 2^32 的 limb×f
 *   直乘全部回绕 → limb 基改 2^16：limb×f+carry ≤ 2^16×2^16+2^16 < 3^40，guest 字装得下。
 * 所有依赖基宽的常数（容量 / 窗口 / 误差界单位 / 3^k 与 10^k 分块因子）按 TRV_DL_LB 派生；
 * 出口 trv_dl_pack 做「二进制重建」：内核内部是 2^16 权重的 limb 序，出口按二进制
 * 2^16 权重拼出真值再拆成 hi/lo 两个 32 位二进制半部（消费方 raw = hi×2^64 + lo，
 * cc/cg/be_float.c 与 libc-musl/musl/strtod.c 语义不变）。 */
#ifdef __TRIRV__
#define TRV_DL_LB 16                               /* guest：limb 位宽（基 = 2^16）*/
#else
#define TRV_DL_LB 32                               /* host：limb 位宽（基 = 2^32，口径不动）*/
#endif
/* Knuth D 商位守卫：商 < 2^64 折算成 limb 位数（host 2^32 基 = 2 位、guest 2^16 基 = 4 位） */
#define TRV_DL_QDIG (64/TRV_DL_LB)
#if TRV_DL_LB == 16
#define TRV_DL_BASE 65536ULL
#define TRV_DL_P3BLK 59049ULL                      /* 3^10 < 2^16：×3^k 的分块因子 */
#define TRV_DL_P3EXP 10
#define TRV_DL_P10BLK 10000ULL                     /* 10^4 < 2^16（10^5 > 2^16 不行）*/
#define TRV_DL_P10EXP 4
#define TRV_DL_P10SKIP 15                          /* 尾部细化：dc ≥ 2^15·nc 才敢整块 ×10^4（10^4 < 2^14）*/
#define TRV_DL_SLIMBS 256                          /* 4096 位 = 256 × 16 */
#define TRV_DL_LIMBS 3584                          /* 57344 位 = 3584 × 16 */
#define TRV_DL_KLIMBS 212                          /* 1000 位十进制 < 2^3322 → 208 limb + 余量 */
#define TRV_DL_WIN 8                               /* 窗口 128 位 = 8 × 16：54 位商 + 余量 */
#define TRV_DL_RELBITS 112                         /* 每丢一个 limb 至多 2^−16；WIN−1 次丢位 */
#else
#define TRV_DL_BASE 4294967296ULL                  /* 2^32：limb 进制，只用乘除取模，不用移位 */
#define TRV_DL_P3BLK 3486784401ULL                 /* 3^20 < 2^32 */
#define TRV_DL_P3EXP 20
#define TRV_DL_P10BLK 1000000000ULL                /* 10^9 < 2^32 */
#define TRV_DL_P10EXP 9
#define TRV_DL_P10SKIP 31                          /* 尾部细化：dc ≥ 2^31·nc 才敢整块 ×10^9（10^9 < 2^30）*/
#define TRV_DL_SLIMBS 128                          /* 常用档 limb 数（4096 位）*/
#define TRV_DL_LIMBS 1792                          /* 大数档（57344 位）*/
#define TRV_DL_KLIMBS 108                          /* 1000 位十进制 < 2^3322 → 104 limb */
#define TRV_DL_WIN 4                               /* 窗口 limb 数：128 位 = 54 位商 + 余量 */
#define TRV_DL_RELBITS 96                          /* 相对误差界的单位：2^−96 = 2^(−32·(TRV_DL_WIN − 1)) */
#endif

typedef unsigned int trv_dl_limb;                 /* host：32 位；guest：40-trit，值恒 < 2^LB */
typedef unsigned long long trv_dl_u64;            /* host：64 位；guest：40-trit，小基积恒 < 3^40 */

#define TRV_DL_KMAX 1000                           /* 进大数的有效数字上限；其余走尾部精确细化 */
#define TRV_DL_KMIN 18                              /* 尾部细化精确的下限：M > 2×3^29 */
#define TRV_DL_LOOPMAX 64                          /* 归一化循环上限：粗估后至多几步 */
#define TRV_DL_TRV_BIAS 29524
#define TRV_DL_TRV_MAXE 59048
#define TRV_DL_P28 22876792454961ULL               /* 3^28（TF40 归一化下界，ADR-01 v2） */
#define TRV_DL_P29 68630377364883ULL               /* 3^29（TF40 尾数字段容量 3^k） */

#define TRV_DL_FIN 0                               /* 有限值 */
#define TRV_DL_INF 1                               /* 上溢 → ±Inf */
#define TRV_DL_ZERO 2                              /* 下溢 / 全零 → ±0 */
#define TRV_DL_ERR_CAP 1                           /* 内部：limb 容量溢出（按定容推导不应发生）*/
#define TRV_DL_ERR_LOOP 2                          /* 内部：归一化循环超上限 */
#define TRV_DL_ERR_DIV 3                           /* 内部：除法不变量被破坏 */
#define TRV_DL_ERR_UNC 4                           /* 内部：窗口路径判定不了，落回精确路径 */
#define TRV_DL_ERRBIG 65536                         /* 相对误差界计数到这个量级即落回（正常输入远到不了）*/
#define TRV_DL_PATH_EXACT 0                        /* 精确路径直接出结果 */
#define TRV_DL_PATH_WIN 1                          /* 窗口路径出结果 */
#define TRV_DL_PATH_FALLBACK 2                     /* 窗口路径判定不了，精确路径出结果 */

/* 大数视图：limb 存储由调用方提供，小端；n = 0 即零，n 之上的 limb 不读。
 * 窗口模式（drop ≠ 0，cap 必须等于 TRV_DL_WIN）另带两个字段：
 *   sh   低位被丢掉的 limb 个数——真值 = M×(1 + ρ)×2^(32·sh)，M = 现有 limb 的值，下界的位数含这 32·sh 位；
 *   err  相对误差界的计数：0 ≤ ρ < err×2^−96。err = 0 即精确。
 * 用相对界而不用绝对界：精确乘法（不丢 limb）不改变相对误差；每丢一个 limb 至多加 2^−96
 * （丢过之后窗口里至少还剩 TRV_DL_WIN − 1 个 limb 的有效位）。绝对界会在「×10^9 没丢 limb」
 * 的步骤放大 10^9 倍、随后每步只衰减 0.233，残差随机上行直至溢出——实测 2×10^14085 第 138 步饱和。 */
typedef struct { trv_dl_limb *w; int cap; int n; int sh; trv_dl_u64 err; int drop; } TrvDlBig;
/* 层 1–3 的扫描结果。m = 前 k 位有效数字的大数（层 2）。 */
typedef struct {
    int neg;            /* 取负 */
    int has_digit;      /* 是否出现过数字（否 → 「没有转换」，consumed = 0）*/
    int n;              /* 有效数字总数（去前导零）*/
    int k;              /* 进了大数的有效数字个数，≤ TRV_DL_KMAX；n > k 时其余是尾部 */
    int exp10;          /* 文本里的十进制指数 */
    int sfrac;          /* 有效数字中位于小数点后的个数 */
    int lzfrac;         /* 小数点后的前导零个数（不显著，但占小数位）*/
    int tail_pos;       /* 第 k+1 个有效数字的下标（尾部起点）*/
    int dig_end;        /* 数字串结束下标（尾部终点）*/
    int consumed;       /* 合法十进制主体序列的长度（strtod 据此设 endptr）*/
    int sep;            /* 文本里是否允许数字分隔符 ' */
    TrvDlBig m;
} TrvDlScan;
typedef struct { trv_dl_u64 hi, lo; int kind, consumed, has_digit, neg; int path, werr; } TrvDlOut;
/* 层 5–6 的工作区：a=num、b=den、c/d/e=除法暂存、f=尾部细化的 (den − 2·rem)×M。 */
typedef struct { TrvDlBig a, b, c, d, e, f; } TrvDlWork;

static int trv_dl_kmax = TRV_DL_KMAX;              /* 白盒钩子可调小，逼短字面量走尾部精确细化（≥ TRV_DL_KMIN）*/
static int trv_dl_window = TRV_DL_WINDOW;          /* 窗口路径开关：0 = 全部走精确路径（同构对拍：两版输出必须逐字节相同）*/
static int trv_dl_kcap(void){ return trv_dl_kmax<TRV_DL_KMIN?TRV_DL_KMIN:(trv_dl_kmax>TRV_DL_KMAX?TRV_DL_KMAX:trv_dl_kmax); }

/* ---------------------------------------------------------------- 大数原语 */
static trv_dl_u64 trv_dl_pow2(int k){ trv_dl_u64 r=1; while(k-->0) r*=2; return r; }
static trv_dl_u64 trv_dl_powi(trv_dl_u64 b,int k){ trv_dl_u64 r=1; while(k-->0) r*=b; return r; }
static void trv_dl_init(TrvDlBig *a,trv_dl_limb *w,int cap){ a->w=w; a->cap=cap; a->n=0; a->sh=0; a->err=0; a->drop=0; }
static void trv_dl_zero(TrvDlBig *a){ a->n=0; a->sh=0; a->err=0; }
static int trv_dl_zero_p(const TrvDlBig *a){ return a->n==0; }
static void trv_dl_trim(TrvDlBig *a){ while(a->n>0&&a->w[a->n-1]==0) a->n--; }
static int trv_dl_topbits(const TrvDlBig *a){
    trv_dl_limb t; int b=0;
    if(a->n==0) return 0;
    t=a->w[a->n-1]; while(t){ b++; t/=2; }
    return b;
}
/* 下界的位数：窗口模式下含被丢掉的 LB·sh 位。 */
static int trv_dl_bitlen(const TrvDlBig *a){ return a->n==0?0:TRV_DL_LB*a->sh+(a->n-1)*TRV_DL_LB+trv_dl_topbits(a); }
static void trv_dl_set_u(TrvDlBig *a,trv_dl_u64 v){
    a->w[0]=(trv_dl_limb)(v%TRV_DL_BASE); a->w[1]=(trv_dl_limb)(v/TRV_DL_BASE); a->n=2; a->sh=0; a->err=0; trv_dl_trim(a);
}
static void trv_dl_copy(TrvDlBig *d,const TrvDlBig *s){
    int i; for(i=0;i<s->n;i++) d->w[i]=s->w[i]; d->n=s->n; d->sh=s->sh; d->err=s->err;
}
static int trv_dl_cmp(const TrvDlBig *a,const TrvDlBig *b){
    int i;
    if(a->n!=b->n) return a->n<b->n?-1:1;
    for(i=a->n-1;i>=0;i--) if(a->w[i]!=b->w[i]) return a->w[i]<b->w[i]?-1:1;
    return 0;
}
/* a -= b（要求 a ≥ b）。借位用比较判，不靠无符号回绕——guest 的整数是 40-trit，不在 2^64 回绕。 */
static void trv_dl_sub(TrvDlBig *a,const TrvDlBig *b){
    int i; trv_dl_u64 borrow=0;
    for(i=0;i<a->n;i++){
        trv_dl_u64 ai=a->w[i], bi=(trv_dl_u64)(i<b->n?b->w[i]:0)+borrow;
        if(ai<bi){ a->w[i]=(trv_dl_limb)(ai+TRV_DL_BASE-bi); borrow=1; }
        else{ a->w[i]=(trv_dl_limb)(ai-bi); borrow=0; }
    }
    trv_dl_trim(a);
}
/* 相对误差界折成绝对界（大整数）：ε < err×M×2^−96，取上界 ⌊err×M/2^96⌋ + 1；err = 0 即 0。
 * 自低向高一遍乘加，只留商（第 TRV_DL_RELBITS/TRV_DL_LB 个 limb 起）的 limb。容量不足返回 -1。 */
static int trv_dl_errbig(TrvDlBig *dst,const TrvDlBig *a){
    trv_dl_u64 carry=0; int i,j=0;
    trv_dl_zero(dst);
    if(a->err==0) return 0;
    if(a->err>=TRV_DL_BASE) return -1;
    for(i=0;i<a->n;i++){
        trv_dl_u64 t=(trv_dl_u64)a->w[i]*a->err+carry;
        carry=t/TRV_DL_BASE;
        if(i>=TRV_DL_RELBITS/TRV_DL_LB){
            if(j>=dst->cap) return -1;
            dst->w[j++]=(trv_dl_limb)(t%TRV_DL_BASE);
        }
    }
    if(carry&&a->n>=TRV_DL_RELBITS/TRV_DL_LB){       /* 末位进位是乘积的第 a->n 个 limb，够到商才留 */
        if(j>=dst->cap) return -1;
        dst->w[j++]=(trv_dl_limb)carry;
    }
    dst->n=j;
    for(i=0;i<dst->n;i++){                      /* +1：上界严格大于 err×M/2^96 */
        trv_dl_u64 t=(trv_dl_u64)dst->w[i]+1;
        dst->w[i]=(trv_dl_limb)(t%TRV_DL_BASE);
        if(t<TRV_DL_BASE) break;
    }
    if(i==dst->n){ if(j>=dst->cap) return -1; dst->w[j]=1; dst->n=j+1; }
    return 0;
}
/* x×2^(32·(shx − lo)) 与 (y + my)×2^(32·(shy − lo)) 之比的符号：1 / 0 / −1。my 在 y 的尺度上。
 * 两边都按绝对下标对齐，自低向高逐位算 x − y − my，借位取 0/1/2。k 取遍 [lo, top)。 */
static int trv_dl_cmp_win(const TrvDlBig *x,const TrvDlBig *y,const TrvDlBig *my,int lo,int top){
    int k,borrow=0,nonzero=0;
    for(k=lo;k<top;k++){
        int ix=k-x->sh, iy=k-y->sh;
        trv_dl_u64 xv=(ix>=0&&ix<x->n)?x->w[ix]:0ULL;
        trv_dl_u64 debt=(iy>=0&&iy<y->n)?y->w[iy]:0ULL;     /* y 的 limb + my 的 limb + 低位借位 < 2^33 */
        if(iy>=0&&iy<my->n) debt+=my->w[iy];
        debt+=(trv_dl_u64)borrow;
        if(xv>=debt) borrow=0;
        else borrow=(int)((debt-xv+TRV_DL_BASE-1)/TRV_DL_BASE);   /* 1 或 2 */
        if(xv+TRV_DL_BASE*(trv_dl_u64)borrow-debt!=0) nonzero=1;
    }
    if(borrow) return -1;
    return nonzero?1:0;
}
/* 带误差界的比较。X = A×(1 + ρa)×2^(32·sha)，Y = B×(1 + ρb)×2^(32·shb)，ρa×A < abs(a)、ρb×B < abs(b)。
 * 对齐到较细的尺度后（c1 = A − (B + abs b) 的符号，c2 = B − (A + abs a) 的符号）：
 *   X > Y 必然 ⟺ A > B + abs(b)，或相等且 abs(b) > 0（不精确的一侧上界取不到）；
 *   X < Y 必然 ⟺ B > A + abs(a)，或相等且 abs(a) > 0。
 * 返回 −1/0/1 = 必然（0 = 两边都精确且相等）；否则两个区间交叠，返回 2 = 判定不了。 */
static int trv_dl_wcmp(const TrvDlBig *a,const TrvDlBig *b){
    trv_dl_limb tm[TRV_DL_WIN+3],tn[TRV_DL_WIN+3]; TrvDlBig mb,ma;
    int lo=a->sh<b->sh?a->sh:b->sh, top=a->sh+a->n, c1, c2;
    trv_dl_init(&mb,tm,TRV_DL_WIN+3); trv_dl_init(&ma,tn,TRV_DL_WIN+3);
    if(trv_dl_errbig(&mb,b)||trv_dl_errbig(&ma,a)) return 2;
    if(b->sh+b->n>top) top=b->sh+b->n;
    if(b->sh+mb.n>top) top=b->sh+mb.n;
    if(a->sh+ma.n>top) top=a->sh+ma.n;
    top++;                                    /* 借位多看一位 */
    c1=trv_dl_cmp_win(a,b,&mb,lo,top);
    c2=trv_dl_cmp_win(b,a,&ma,lo,top);
    if(c1>0||(c1==0&&mb.n>0)) return 1;
    if(c2>0||(c2==0&&ma.n>0)) return -1;
    return (c1==0&&mb.n==0&&ma.n==0)?0:2;
}
/* d ← s 在低位补 k 个零 limb：同一个真值换成细 k 档的尺度（M×2^(32k)，sh − k）。只搬下界，
 * 误差界不动——调用方按自己的尺度用它。容量不足返回 -1。 */
static int trv_dl_rescale(TrvDlBig *d,const TrvDlBig *s,int k){
    int i;
    if(s->n==0){ trv_dl_zero(d); return 0; }
    if(s->n+k>d->cap) return -1;
    for(i=0;i<k;i++) d->w[i]=0;
    for(i=0;i<s->n;i++) d->w[i+k]=s->w[i];
    d->n=s->n+k; d->sh=s->sh-k; d->err=0;
    return 0;
}
/* a ×= f（f < 2^32；积 < 2^64）。
 * 定容模式（drop = 0）：容量溢出返回 -1，不静默丢进位。
 * 窗口模式（drop ≠ 0）：窗口已满时丢掉最低一个 limb——真值 = (M + ε)×2^(32·sh) 的 ε 并入
 * 相对误差界，每丢一个 limb 计数加一（见 TrvDlBig 的说明）。不丢 limb 的乘法是精确的，界不变。 */
static int trv_dl_mul_small(TrvDlBig *a,trv_dl_u64 f){
    trv_dl_u64 carry=0; int i;
    for(i=0;i<a->n;i++){
        trv_dl_u64 t=(trv_dl_u64)a->w[i]*f+carry;
        a->w[i]=(trv_dl_limb)(t%TRV_DL_BASE); carry=t/TRV_DL_BASE;
    }
    if(carry){                                   /* 进位恒为单个 limb */
        if(a->n>=a->cap){
            if(!a->drop) return -1;
            for(i=0;i+1<a->n;i++) a->w[i]=a->w[i+1];
            a->n--; a->sh++; a->err++;
        }
        a->w[a->n++]=(trv_dl_limb)(carry%TRV_DL_BASE);
    }
    return 0;
}
/* a += v（v < 2^32）。容量溢出返回 -1。 */
static int trv_dl_add_small(TrvDlBig *a,trv_dl_u64 v){
    trv_dl_u64 c=v; int i;
    for(i=0;i<a->n&&c;i++){
        trv_dl_u64 t=(trv_dl_u64)a->w[i]+c;
        a->w[i]=(trv_dl_limb)(t%TRV_DL_BASE); c=t/TRV_DL_BASE;
    }
    while(c){
        if(a->n>=a->cap) return -1;
        a->w[a->n++]=(trv_dl_limb)(c%TRV_DL_BASE); c/=TRV_DL_BASE;
    }
    return 0;
}
/* a ×= 3^k：按 TRV_DL_P3BLK = 3^TRV_DL_P3EXP < 2^LB 分块，零头 3^(k mod TRV_DL_P3EXP) 合成一个因子（< 2^LB）。
 * 零头不拆成逐个 ×3：窗口模式下逐个 ×3 不丢 limb 时误差界按绝对单位连乘放大。 */
static int trv_dl_mul_pow3(TrvDlBig *a,int k){
    while(k>=TRV_DL_P3EXP){ if(trv_dl_mul_small(a,TRV_DL_P3BLK)) return -1; k-=TRV_DL_P3EXP; }
    if(k>0){ if(trv_dl_mul_small(a,trv_dl_powi(3,k))) return -1; }
    return 0;
}
/* a ×= 10^k：按 TRV_DL_P10BLK = 10^TRV_DL_P10EXP 分块，零头合成一个因子。 */
static int trv_dl_mul_pow10(TrvDlBig *a,int k){
    while(k>=TRV_DL_P10EXP){ if(trv_dl_mul_small(a,TRV_DL_P10BLK)) return -1; k-=TRV_DL_P10EXP; }
    if(k>0){ if(trv_dl_mul_small(a,trv_dl_powi(10,k))) return -1; }
    return 0;
}
/* acc += f × x × B^shift（f < 2^32）。尾部细化里算 (den − 2·rem)×M 用。容量溢出返回 -1。 */
static int trv_dl_mac(TrvDlBig *acc,const TrvDlBig *x,trv_dl_limb f,int shift){
    trv_dl_u64 carry=0; int i;
    if(f==0) return 0;
    while(acc->n<shift){                          /* 低位补零：n 以内的 limb 必须有效，不依赖调用方 */
        if(acc->n>=acc->cap) return -1;
        acc->w[acc->n++]=0;
    }
    for(i=0;;i++){
        trv_dl_u64 t=(i<x->n?(trv_dl_u64)x->w[i]*(trv_dl_u64)f:0ULL)+carry;
        trv_dl_limb lo=(trv_dl_limb)(t%TRV_DL_BASE);
        carry=t/TRV_DL_BASE;
        if(i>=x->n&&lo==0&&carry==0) break;        /* 末轮只剩零：无事可做 */
        if(i+shift>=acc->cap) return -1;
        {   trv_dl_u64 s2=(i+shift<acc->n?(trv_dl_u64)acc->w[i+shift]:0ULL)+lo;
            acc->w[i+shift]=(trv_dl_limb)(s2%TRV_DL_BASE); carry+=s2/TRV_DL_BASE; }
        if(i+shift+1>acc->n) acc->n=i+shift+1;
        if(i>=x->n&&carry==0) break;               /* 末轮的进位已写入 */
    }
    return 0;
}
/* u × 2^s 的第 i 个 limb（s > 0；pow_lo = 2^s，pow_hi = 2^(32−s)），不落整块存储。 */
static trv_dl_u64 trv_dl_ulimb(const TrvDlBig *u,int i,trv_dl_u64 pow_lo,trv_dl_u64 pow_hi){
    trv_dl_u64 v=0;
    if(i<u->n) v+=(trv_dl_u64)(u->w[i]%pow_hi)*pow_lo;
    if(i>0&&i-1<u->n) v+=(trv_dl_u64)u->w[i-1]/pow_hi;
    return v;
}
static int trv_dl_append(TrvDlBig *r,trv_dl_u64 limb){
    int i;
    if(r->n>=r->cap) return -1;
    for(i=r->n;i>0;i--) r->w[i]=r->w[i-1];
    r->w[0]=(trv_dl_limb)limb; r->n++;
    return 0;
}
/* 除法一步：r ← r mod vn，返回商在本步的 limb（< 2^32）。vn 已规格化（最高 limb ≥ 2^31），
 * 两位估商至多大 2；估大了就地加回。只用 64 位以内的乘法与比较，不需要 128 位中间量。 */
static trv_dl_u64 trv_dl_step(TrvDlBig *r,const TrvDlBig *vn){
    int n2=vn->n,i,borrow; trv_dl_u64 d1=vn->w[n2-1],r2,r1,qhat;
    for(i=r->n;i<=n2;i++) r->w[i]=0;
    r->n=n2+1;
    r2=r->w[n2]; r1=r->w[n2-1];
    qhat=(r2>=d1)?TRV_DL_BASE-1:(r2*TRV_DL_BASE+r1)/d1;
    if(qhat!=0){
        trv_dl_u64 carry=0;
        for(i=0;i<n2;i++){
            trv_dl_u64 t=qhat*(trv_dl_u64)vn->w[i]+carry;
            trv_dl_limb lo=(trv_dl_limb)(t%TRV_DL_BASE), ai=r->w[i];
            carry=t/TRV_DL_BASE;
            if(ai<lo){ r->w[i]=(trv_dl_limb)(ai+TRV_DL_BASE-lo); carry+=1; }
            else r->w[i]=(trv_dl_limb)(ai-lo);
        }
        borrow=0;
        if(r->w[n2]<carry){ r->w[n2]=(trv_dl_limb)(r->w[n2]+TRV_DL_BASE-carry); borrow=1; }
        else r->w[n2]=(trv_dl_limb)(r->w[n2]-carry);
        while(borrow){                      /* 估商大 1 或 2：加回 vn，商减一 */
            trv_dl_u64 c=0,t;
            qhat--;
            for(i=0;i<n2;i++){ t=(trv_dl_u64)r->w[i]+vn->w[i]+c; r->w[i]=(trv_dl_limb)(t%TRV_DL_BASE); c=t/TRV_DL_BASE; }
            t=(trv_dl_u64)r->w[n2]+c; r->w[n2]=(trv_dl_limb)(t%TRV_DL_BASE); borrow=(t<TRV_DL_BASE);
        }
    }
    trv_dl_trim(r);
    return qhat;
}
/* 小商除法（Knuth 算法 D 的线性特例）：q = floor(u/v)，要求 u < v×2^64、v ≠ 0。
 * vn / r / rem 是暂存与余数。先把 v 规格化（×2^s 使最高 limb ≥ 2^31）；商 < 2^64 ⇒ 只有
 * 最后两步的估商非零，之前的部分余数恒等于 u×2^s 的高位，直接拷贝——总代价线性。
 * 余数 = 最后的部分余数 ÷ 2^s。返回 0，或内部错（不变量被破坏）。 */
static int trv_dl_divmod(const TrvDlBig *u,const TrvDlBig *v,TrvDlBig *vn,TrvDlBig *r,TrvDlBig *rem,
                         trv_dl_u64 *qout){
    int n2=v->n,n1p,i,s,Q,qn; trv_dl_u64 pow_lo=1,pow_hi,q,dig;
    trv_dl_u64 qd[TRV_DL_QDIG+4];
    if(n2==0||u->n>v->n+TRV_DL_QDIG) return -1;
    if(u->n==0){ *qout=0; trv_dl_zero(rem); return 0; }
    s=TRV_DL_LB-trv_dl_topbits(v);
    pow_hi=trv_dl_pow2(TRV_DL_LB-s);
    trv_dl_copy(vn,v);
    if(s){ pow_lo=trv_dl_pow2(s); if(trv_dl_mul_small(vn,pow_lo)) return -1; }
    n1p=u->n;
    if(s&&u->w[u->n-1]/pow_hi!=0) n1p++;
    /* Knuth D 商位循环泛化（按 TRV_DL_LB 派生商位数，host 2^32 基 = 2 位、guest 2^16 基 =
     * 4 位；原实现把「商 = q1×BASE+q0」两位结构写死在 32 位基上，guest 下商位翻倍 →
     * u->n>v->n+2 守卫与两位出口双双失效 → ERR_DIV → guest strtod 全量 NaN）。 */
    Q=n1p-n2+1;                                   /* 规格化除数 ⇒ 商恰 Q 位（Knuth D）*/
    if(Q<1) Q=1;                                  /* u 比 v 短：商 0，仍走一次 step 保证余数正确 */
    trv_dl_zero(r);
    for(i=n1p-1;i>=Q;i--)                         /* 预载位置 ≥ Q 的高位（n2−1 个 limb）*/
        if(trv_dl_append(r,trv_dl_ulimb(u,i,pow_lo,pow_hi))) return -1;
    qn=0;
    for(i=Q-1;i>=0;i--){                          /* 逐位下移取商位（位置 Q−1..0）*/
        if(trv_dl_append(r,trv_dl_ulimb(u,i,pow_lo,pow_hi))) return -1;
        dig=trv_dl_step(r,vn);
        if(dig>=TRV_DL_BASE) return -1;
        qd[qn++]=dig;
    }
    if(trv_dl_cmp(r,vn)>=0) return -1;            /* 不变量：余数 < 除数 */
    q=0;
    for(i=0;i<qn;i++) q+=qd[i]*trv_dl_powi(TRV_DL_BASE,qn-1-i);
    *qout=q;
    if(s==0) trv_dl_copy(rem,r);
    else{
        trv_dl_u64 hi=pow_lo, lo=pow_hi;
        for(i=0;i<r->n;i++)
            rem->w[i]=(trv_dl_limb)((trv_dl_u64)r->w[i]/hi+(i+1<r->n?((trv_dl_u64)r->w[i+1]%hi)*lo:0ULL));
        rem->n=r->n; trv_dl_trim(rem);
    }
    return 0;
}

/* ---------------------------------------------------------------- 层 1–3：扫描 */
static char trv_dl_at(const char *s,int len,int i){ return (len<0||i<len)?s[i]:(char)0; }
static int trv_dl_isspace(char c){ return c==' '||c=='\t'||c=='\n'||c=='\v'||c=='\f'||c=='\r'; }
/* 数字分隔符（C23）：仅 allow_sep 且「' 后随数字」时才算分隔符。strtod 传 0——库函数的
 * 主体序列里没有分隔符，' 处即停。 */
static int trv_dl_sep(const char *s,int len,int i,int allow_sep){
    char c=trv_dl_at(s,len,i),d;
    if(!allow_sep||c!='\'') return 0;
    d=trv_dl_at(s,len,i+1);
    return d>='0'&&d<='9';
}
/* 尾部的下一个数字；到尾部终点返回 -1。 */
static int trv_dl_next_digit(const char *s,int len,int *pos,int end,int allow_sep){
    while(*pos<end){
        char c=trv_dl_at(s,len,*pos);
        (*pos)++;
        if(c=='\''&&allow_sep) continue;
        if(c=='.') continue;
        if(c>='0'&&c<='9') return c-'0';
    }
    return -1;
}
/* 层 1–3：文本 → TrvDlScan。len < 0 表示以 NUL 结尾。返回 0 或内部错。 */
static int trv_dl_scan(const char *s,int len,int allow_sep,TrvDlScan *st){
    int i=0,dot=0,seen=0,ev=0,en=0,j,any,kmax=trv_dl_kcap();
    st->neg=0; st->has_digit=0; st->n=0; st->k=0; st->exp10=0; st->sfrac=0; st->lzfrac=0;
    st->tail_pos=0; st->dig_end=0; st->consumed=0; st->sep=allow_sep;
    trv_dl_zero(&st->m);
    while(trv_dl_isspace(trv_dl_at(s,len,i))) i++;
    if(trv_dl_at(s,len,i)=='+') i++;
    else if(trv_dl_at(s,len,i)=='-'){ st->neg=1; i++; }
    for(;;){
        char c=trv_dl_at(s,len,i); int d=-1;
        if(trv_dl_sep(s,len,i,allow_sep)){ i++; continue; }
        if(c>='0'&&c<='9') d=c-'0';
        else if(c=='.'&&!dot){ dot=1; i++; continue; }
        if(d<0) break;
        i++; st->has_digit=1;
        if(!seen){ if(d==0){ if(dot) st->lzfrac++; continue; } seen=1; }
        st->n++;
        if(dot) st->sfrac++;
        if(st->n<=kmax){                          /* 层 2：M = M×10 + d，全程大数 */
            if(trv_dl_mul_small(&st->m,10)||trv_dl_add_small(&st->m,(trv_dl_u64)d)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
            st->k++;
        }else if(st->n==kmax+1) st->tail_pos=i-1;
    }
    st->dig_end=i;
    if(trv_dl_at(s,len,i)=='e'||trv_dl_at(s,len,i)=='E'){
        j=i+1;
        if(trv_dl_at(s,len,j)=='+') j++;
        else if(trv_dl_at(s,len,j)=='-'){ en=1; j++; }
        any=0;
        for(;;){
            char c;
            if(trv_dl_sep(s,len,j,allow_sep)){ j++; continue; }
            c=trv_dl_at(s,len,j);
            if(c<'0'||c>'9') break;
            if(ev<=99999999) ev=ev*10+(c-'0'); else ev=999999999;   /* 饱和：远在值域之外 */
            any=1; j++;
        }
        if(any){ st->exp10= en? -ev: ev; i=j; }  /* 指数后无数字：e 不消费 */
    }
    st->consumed= st->has_digit? i:0;
    return 0;
}
/* 层 3：相对前缀 M 的十进制指数。完整数字串 = M×10^(n−k) + T，故 E10 = exp10 − lzfrac − sfrac + n − k。 */
static int trv_dl_e10(const TrvDlScan *st){ return st->exp10-st->lzfrac-st->sfrac+st->n-st->k; }
/* 这份字面量需要多少 limb（层 5–6 的最大整数 + 余量；尾部细化还要 (den − 2·rem)×M）。 */
static int trv_dl_need(const TrvDlScan *st){
    int e=trv_dl_e10(st), base=(e>=0?e+st->k:-e), bits=base*3322/1000+192;
    if(st->n>st->k) bits+=st->k*3322/1000+16;
    return bits/TRV_DL_LB+2;
}

/* ---------------------------------------------------------------- 层 6′：尾部与门槛的精确比较 */
/* 返回 T/10^extra 与 c = base×M/(2·dc)（base = den − 2·rem，调用方已证 2·rem < den）之比：
 * +1 尾部更大、0 恰好平局、−1 门槛更大；≤ −2 为内部错。 */
static int trv_dl_tail_cmp(const TrvDlScan *st,const char *s,int len,int c2,TrvDlBig *base,TrvDlBig *dc,
                           TrvDlBig *nc,TrvDlBig *vn,TrvDlBig *r,TrvDlBig *rem){
    int total=st->n-st->k,pos=st->tail_pos,i,d,z,done=0; trv_dl_u64 q;
    for(i=0;i<total;i++){ d=trv_dl_next_digit(s,len,&pos,st->dig_end,st->sep); if(d>0) break; }
    if(i==total) return (c2==0)?0:-1;             /* 尾部全零：T = 0；门槛为 0（前缀恰在中点）即精确平局 */
    z=i;
    if(c2==0) return 1;                           /* 门槛为 0 而尾部非零：F > c */
    trv_dl_sub(base,rem); trv_dl_sub(base,rem);
    trv_dl_zero(nc);
    for(i=0;i<st->m.n;i++) if(trv_dl_mac(nc,base,st->m.w[i],i)) return -TRV_DL_ERR_CAP;
    if(trv_dl_mul_small(dc,2)) return -TRV_DL_ERR_CAP;
    while(done<z){                                /* 跳过尾部的前导零；门槛在这些位上非零则 c > F */
        if(trv_dl_cmp(nc,dc)>=0) return -1;       /* c ≥ 1 > F：尾部不可能越过门槛 */
        if(z-done>=TRV_DL_P10EXP&&trv_dl_bitlen(dc)-trv_dl_bitlen(nc)>=TRV_DL_P10SKIP){
            if(trv_dl_mul_small(nc,TRV_DL_P10BLK)) return -TRV_DL_ERR_CAP;   /* nc×10^P10EXP < dc：这些位门槛恒为 0 */
            done+=TRV_DL_P10EXP; continue;
        }
        if(trv_dl_mul_small(nc,10)) return -TRV_DL_ERR_CAP;
        done++;
        if(trv_dl_cmp(nc,dc)>=0){
            if(trv_dl_divmod(nc,dc,vn,r,rem,&q)) return -TRV_DL_ERR_DIV;
            if(q!=0) return -1;
            trv_dl_copy(nc,rem);
        }
    }
    pos=st->tail_pos;                             /* 游标回到尾部起点：找 z 时越过了第一个非零数字 */
    for(i=0;i<z;i++) trv_dl_next_digit(s,len,&pos,st->dig_end,st->sep);
    for(i=z;i<total;i++){
        d=trv_dl_next_digit(s,len,&pos,st->dig_end,st->sep);
        if(d<0) d=0;
        if(trv_dl_cmp(nc,dc)>=0) return -1;       /* 门槛的整数部分非零 */
        if(trv_dl_mul_small(nc,10)) return -TRV_DL_ERR_CAP;
        if(trv_dl_cmp(nc,dc)<0) q=0;              /* c×10^(i+1) < 1：本位门槛数字是 0 */
        else{
            if(trv_dl_divmod(nc,dc,vn,r,rem,&q)) return -TRV_DL_ERR_DIV;
            trv_dl_copy(nc,rem);
        }
        if((int)q>d) return -1;
        if((int)q<d) return 1;
    }
    return trv_dl_zero_p(nc)?0:-1;                /* 门槛还有非零数字 → c > F */
}

/* ---------------------------------------------------------------- 层 7：打包 */
/* raw = q + e×3^29（取负再 + 3^39 = 59049×3^29），出口二进制重建（guest 修复 2026-12-29）：
 * 内部以 2^LB 权重的 limb 序累加三项（每项都是单个 u64 乘积 < 3^40，guest 字装得下），
 * 出口按二进制 2^LB 权重 Horner 重建真值——消费方（be_float / strtod）按
 * raw = hi×2^64 + lo 解释，lo 就是完整的二进制 64 位 raw，hi 恒 0，语义不变。 */
static void trv_dl_pack(trv_dl_u64 q,int e,int neg,TrvDlOut *out){
    trv_dl_limb w[6]; int i;
    trv_dl_u64 t,c; int n2=(neg?3:2);             /* 项：q、e×3^29（、59049×3^29）*/
    trv_dl_u64 term[3];
    term[0]=q; term[1]=(trv_dl_u64)e*TRV_DL_P29; if(neg) term[2]=59049ULL*TRV_DL_P29;
    for(i=0;i<6;i++) w[i]=0;
    for(i=0;i<n2;i++){
        c=term[i]; int j=0;
        while(c&&j<6){                            /* 值域保证 raw < 3^40 < 2^64 → ≤ 6 个 16 位 limb（host 用不满）*/
            t=(trv_dl_u64)w[j]+c%TRV_DL_BASE;
            w[j]=(trv_dl_limb)(t%TRV_DL_BASE); c=c/TRV_DL_BASE+t/TRV_DL_BASE; j++;
        }
    }
#if TRV_DL_LB == 16
    out->lo=(((trv_dl_u64)w[3]*TRV_DL_BASE+w[2])*TRV_DL_BASE+w[1])*TRV_DL_BASE+w[0];
    out->hi=(trv_dl_u64)w[4]+(trv_dl_u64)w[5]*TRV_DL_BASE;
#else
    out->lo=(trv_dl_u64)w[1]*TRV_DL_BASE+w[0];
    out->hi=(trv_dl_u64)w[3]*TRV_DL_BASE+w[2];
#endif
}

/* ---------------------------------------------------------------- 层 5–6：换算、归一化、舍入 */
/* num ← 有效数字大数 M：放得下就是原样；窗口路径放不下时取顶 cap 个 limb，丢掉的部分折进误差界。
 * 定容模式放不下 = 容量推导被破坏，返回 -1。 */
static int trv_dl_top(TrvDlBig *d,const TrvDlBig *s){
    int i,k=s->n-d->cap;
    if(k<=0){ trv_dl_copy(d,s); return 0; }
    if(!d->drop) return -1;
    for(i=0;i<d->cap;i++) d->w[i]=s->w[i+k];
    d->n=d->cap; d->sh=k; d->err=0;
    for(i=0;i<k;i++) if(s->w[i]){ d->err=1; break; }
    return 0;
}
static int trv_dl_compute(const TrvDlScan *st,const char *s,int len,TrvDlWork *wk,TrvDlOut *out){
    TrvDlBig *num=&wk->a,*den=&wk->b,*vn=&wk->c,*r=&wk->d,*rem=&wk->e,*nc=&wk->f;
    TrvDlBig *u,*v;
    int e,x=0,k1,guard,c,c2,cf=-1,up=0,E,delta,cdn,cup; trv_dl_u64 q,en,ed;
    e=trv_dl_e10(st);
    if(trv_dl_top(num,&st->m)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
    trv_dl_set_u(den,1);
    if(e>=0){ if(trv_dl_mul_pow10(num,e)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */ }         /* 层 5：M × 10^E10 */
    else if(trv_dl_mul_pow10(den,-e)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */               /* 层 5：den = 10^|E10| */
    k1=(trv_dl_bitlen(num)-trv_dl_bitlen(den))*6309/10000-28;              /* log3 粗估 */
    if(k1>0){ if(trv_dl_mul_pow3(den,k1)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */ x-=k1; }
    else if(k1<0){ if(trv_dl_mul_pow3(num,-k1)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */ x-=k1; }
    for(guard=0;;guard++){                                                  /* num ≥ den×3^29 → den×3 */
        if(guard>=TRV_DL_LOOPMAX) return TRV_DL_ERR_LOOP;  /* [dl-err] TRV_DL_ERR_LOOP */
        trv_dl_copy(r,den); if(trv_dl_mul_pow3(r,29)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
        c=trv_dl_wcmp(num,r);
        if(c==2) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */
        if(c<0) break;
        if(trv_dl_mul_pow3(den,1)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
        x--;
    }
    for(guard=0;;guard++){                                                  /* num < den×3^28 → num×3 */
        if(guard>=TRV_DL_LOOPMAX) return TRV_DL_ERR_LOOP;  /* [dl-err] TRV_DL_ERR_LOOP */
        trv_dl_copy(r,den); if(trv_dl_mul_pow3(r,28)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
        c=trv_dl_wcmp(num,r);
        if(c==2) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */
        if(c>=0) break;
        if(trv_dl_mul_pow3(num,1)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
        x++;
    }
    /* 窗口路径的尺度对齐：Δ = sh(num) − sh(den)。num 丢掉的 limb 多，尺度粗；给它低位补 Δ 个零 limb
     * 换到 den 的尺度（只搬下界，误差界各按自己的尺度用）。真值之比 ∈ [3^28, 3^29) 给出位数差
     * 52–54，而满窗的存储位数 ∈ [97, 128]：Δ 只能是 0、1、2，负数到不了——出现即当作判定不了。 */
    u=num; v=den; delta=num->sh-den->sh;
    if(delta<0) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */
    if(delta>0){ if(trv_dl_rescale(nc,num,delta)) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */ u=nc; }
    if(trv_dl_divmod(u,v,vn,r,rem,&q)) return TRV_DL_ERR_DIV;  /* [dl-err] TRV_DL_ERR_DIV */               /* q = floor(r)，rem = r − q */
    if(q>TRV_DL_P29) return (num->err||den->err)?TRV_DL_ERR_UNC:TRV_DL_ERR_DIV;   /* 窗口：下界之比贴到 3^29 */
    en=num->err; ed=den->err;
    if(en==0&&ed==0){                                                       /* 两边都精确：2·rem 对 den */
        trv_dl_copy(r,rem); if(trv_dl_mul_small(r,2)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
        c2=trv_dl_cmp(r,den);                                               /* 没有尾部：2·rem == den 即精确平局 */
        if(c2>0) up=1;
        else if(st->n>st->k){ cf=trv_dl_tail_cmp(st,s,len,c2,den,num,nc,vn,r,rem); if(cf<=-2) return -cf; }
        else cf=(c2==0)?0:-1;
        up=(up!=0)||(cf>0)||(cf==0&&TRV_DL_TIE_UP);                         /* 平局即升 */
    }else{
        /* 窗口路径：真值 V = (N + εn) / (D + εd)，N、D 已对齐到 den 的尺度（N 带低位 Δ 个零 limb），
         * εn < enb、εd < edb 是相对界折成的绝对界；r、q 是对「存储的下界」做除法得到的。
         * V − q = (r + εn − q·εd) / (D + εd)，故
         *   必升：2·(r − q·edb) ≥ D + edb      （平局向零取 >）
         *   必降：2·(r + enb×2^(32Δ)) ≤ D
         * 两条都不成立 = 真值区间跨过舍入边界，落回精确路径。下界之比掉出 [3^28, 3^29)、
         * 相对误差界大得反常，同样落回。 */
        trv_dl_limb eb[2*(TRV_DL_WIN+2)],one[1]; TrvDlBig enb,edb,x; int i;
        if(q<TRV_DL_P28) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */
        if(en>=TRV_DL_ERRBIG||ed>=TRV_DL_ERRBIG) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */
        trv_dl_init(&enb,eb,TRV_DL_WIN+2); trv_dl_init(&edb,eb+TRV_DL_WIN+2,TRV_DL_WIN+2);
        trv_dl_init(&x,one,1); x.n=1;
        if(trv_dl_errbig(&enb,num)||trv_dl_errbig(&edb,den)) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */   /* εn < enb，εd < edb */
        trv_dl_copy(r,rem);                                                 /* 必降：enb 在 num 的尺度上，换到 den 的尺度要移 Δ 个 limb */
        for(i=0;i<enb.n;i++){ one[0]=enb.w[i]; if(trv_dl_mac(r,&x,1,delta+i)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */ }
        if(trv_dl_mul_small(r,2)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
        cdn=(trv_dl_cmp(r,v)<=0);
        trv_dl_zero(r);                                                     /* 必升：p = edb×q */
        {   trv_dl_limb ql[4]; int nq=0,j; trv_dl_u64 t=q;
            while(t){ ql[nq++]=(trv_dl_limb)(t%TRV_DL_BASE); t/=TRV_DL_BASE; }   /* q < 3^29：host ≤ 2 limb，guest ≤ 3 limb */
            for(i=0;i<edb.n;i++){
                one[0]=edb.w[i];
                for(j=0;j<nq;j++)
                    if(trv_dl_mac(r,&x,ql[j],i+j)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
            }
        }
        cup=0;
        if(trv_dl_cmp(rem,r)>=0){
            trv_dl_sub(rem,r);
            trv_dl_copy(vn,v);
            if(trv_dl_mul_small(rem,2)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */
            for(i=0;i<edb.n;i++){ one[0]=edb.w[i]; if(trv_dl_mac(vn,&x,1,i)) return TRV_DL_ERR_CAP;  /* [dl-err] TRV_DL_ERR_CAP */ }
            c2=trv_dl_cmp(rem,vn);
            cup=TRV_DL_TIE_UP?(c2>=0):(c2>0);
        }
        if(cup) up=1;
        else if(!cdn) return TRV_DL_ERR_UNC;  /* [dl-err] TRV_DL_ERR_UNC */
    }
    if(up) q++;
    if(q>=TRV_DL_P29){ q=TRV_DL_P28; x--; }                                 /* 进位：值 = q×3^(−x) */
    E=TRV_DL_TRV_BIAS+28-x;
    if(E>=TRV_DL_TRV_MAXE){ trv_dl_pack(0,TRV_DL_TRV_MAXE,st->neg,out); out->kind=TRV_DL_INF; return 0; }
    if(E<=0){ trv_dl_pack(0,0,st->neg,out); out->kind=TRV_DL_ZERO; return 0; }
    trv_dl_pack(q,E,st->neg,out);
    return 0;
}
static void trv_dl_bind(TrvDlWork *wk,trv_dl_limb *buf,int cap){
    trv_dl_init(&wk->a,buf,cap); trv_dl_init(&wk->b,buf+cap,cap); trv_dl_init(&wk->c,buf+2*cap,cap);
    trv_dl_init(&wk->d,buf+3*cap,cap); trv_dl_init(&wk->e,buf+4*cap,cap); trv_dl_init(&wk->f,buf+5*cap,cap);
}
/* 大数档：6 × TRV_DL_LIMBS 的局部数组只在这段栈帧里存在，|十进制指数| 大的字面量才走到这里。 */
static int trv_declit_big(const TrvDlScan *st,const char *s,int len,TrvDlOut *out){
    trv_dl_limb buf[6*TRV_DL_LIMBS];
    TrvDlWork wk;
    trv_dl_bind(&wk,buf,TRV_DL_LIMBS);
    return trv_dl_compute(st,s,len,&wk,out);
}
/* 层 5′：窗口路径的工作区。num/den 各 TRV_DL_WIN 个 limb（drop = 1）；四个暂存分别多留
 * 5 / 5 / 5 / 3 个 limb，给尺度对齐、进位与「误差界 × 商」。 */
static int trv_declit_win(const TrvDlScan *st,const char *s,int len,TrvDlOut *out){
    trv_dl_limb buf[2*TRV_DL_WIN+3*(TRV_DL_WIN+5)+(TRV_DL_WIN+3)];
    TrvDlWork wk; trv_dl_limb *p=buf;
    trv_dl_init(&wk.a,p,TRV_DL_WIN); wk.a.drop=1; p+=TRV_DL_WIN;
    trv_dl_init(&wk.b,p,TRV_DL_WIN); wk.b.drop=1; p+=TRV_DL_WIN;
    trv_dl_init(&wk.c,p,TRV_DL_WIN+5); p+=TRV_DL_WIN+5;
    trv_dl_init(&wk.d,p,TRV_DL_WIN+5); p+=TRV_DL_WIN+5;
    trv_dl_init(&wk.e,p,TRV_DL_WIN+5); p+=TRV_DL_WIN+5;
    trv_dl_init(&wk.f,p,TRV_DL_WIN+3);
    return trv_dl_compute(st,s,len,&wk,out);
}

/* ---------------------------------------------------------------- 入口 */
/* 十进制文本 → TF40 raw。len < 0 表示以 NUL 结尾。返回 0，或内部错（容量 / 循环上限 / 除法
 * 不变量——按定容推导正常输入到不了；此时 raw 为 +0，调用方必须响亮处理）。
 * out->path 记走了哪条路：0 精确、1 窗口、2 窗口判定不了后精确（out->werr 是窗口路径的返回码）。
 * 外部链接：这是两处包含者唯一该调的函数，也是本文件唯一对外的符号（其余全是 static）——
 * 实现标准锁 A 第 1 列把每个模块 .c 单独 -std=c23 -Werror 编译一遍，纯 static 的文件会报 unused function。 */
int trv_declit(const char *s,int len,int allow_sep,TrvDlOut *out){
    if(getenv("TRV_DL_TRACE")) fprintf(stderr,"[dl] entry\n");
    trv_dl_limb mb[TRV_DL_KLIMBS];
    TrvDlScan st; int rc,mag;
    trv_dl_init(&st.m,mb,TRV_DL_KLIMBS);           /* 直接初始化，不经结构体赋值：tri-tcc 把它降级成 memmove 库调用 */
    out->kind=TRV_DL_FIN; out->consumed=0; out->has_digit=0; out->neg=0;
    out->path=TRV_DL_PATH_EXACT; out->werr=0;
    trv_dl_pack(0,0,0,out);
    rc=trv_dl_scan(s,len,allow_sep,&st);
    if(rc) return rc;
    out->consumed=st.consumed; out->has_digit=st.has_digit; out->neg=st.neg;
    if(!st.has_digit){ out->kind=TRV_DL_ZERO; return 0; }   /* 没有转换：+0，consumed = 0（类别码与 raw 的类一致）*/
    if(st.n==0){ trv_dl_pack(0,0,st.neg,out); out->kind=TRV_DL_ZERO; return 0; }
    mag=trv_dl_e10(&st)+st.k;                     /* 层 4：|值| ∈ [10^(mag−1), 10^mag) */
    if(mag>=14100){ trv_dl_pack(0,TRV_DL_TRV_MAXE,st.neg,out); out->kind=TRV_DL_INF; return 0; }
    if(mag<=-14130){ trv_dl_pack(0,0,st.neg,out); out->kind=TRV_DL_ZERO; return 0; }
    if(trv_dl_window&&st.n==st.k){               /* 层 5′：没有尾部，先走窗口路径；判定不了再走精确路径 */
        rc=trv_declit_win(&st,s,len,out);
        if(rc==0){ out->path=TRV_DL_PATH_WIN; return 0; }
        out->path=TRV_DL_PATH_FALLBACK; out->werr=rc;
    }
    if(trv_dl_need(&st)<=TRV_DL_SLIMBS){
        trv_dl_limb buf[6*TRV_DL_SLIMBS];
        TrvDlWork wk;
        trv_dl_bind(&wk,buf,TRV_DL_SLIMBS);
        rc=trv_dl_compute(&st,s,len,&wk,out);
    }else rc=trv_declit_big(&st,s,len,out);
    if(rc) trv_dl_pack(0,0,0,out);
    return rc;
}

#endif
