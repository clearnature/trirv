/* host-only, binary shift: 本文件在宿主上构建/运行，<< >> 与 & | ^ 是宿主二进制语义，不进入 guest 自举路径。 */
/*
 * TriRV VM —— C 高性能实现（独立 CVM 目录；语义对齐 vm/py/vm.py / isa.py）
 *
 * 数据模型：20-trit 指令字，40-trit 寄存器字（平衡三补码），tryte 编址内存。
 * 优化：
 *   1) 预译码：加载时把 3^k 加权指令字解码成结构化 Op，执行期零译码。
 *   2) __int128 承载 40 trit（3^40 = 12157665459056928801 恰好装进 uint64，
 *      ADR-01 v2 的核心红利）。
 *   3) 查表 trit 展开 + AVX2 向量化逐 trit min/max（TMAX/TMIN/TAND/TOR/TNOT）。
 *   4) OpenMP 多程序批量并行。
 *
 * 编译（在仓库根目录）：
 *   gcc -O3 -march=native -fopenmp -o vm/bin/trirv_vm vm/c/vm.c -lm
 *   gcc -O3 -fopenmp -o vm/bin/trirv_vm_portable vm/c/vm.c -lm   # 无 SIMD 可移植版
 */
#define _GNU_SOURCE
#pragma GCC diagnostic ignored "-Wunused-result"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <signal.h>
#include "../../float/float.h"  /* F 扩展：TF 三进制浮点（P2）；vm/c/vm.c → 仓库根/float/float.h */
#include "cvm_targets.h"        /* 由 isa/gen_cvm_targets.py 从 isa/targets 生成 */

/* S2.1 宿侧 out-of-band telemetry（默认关；env TRV_VM_TELEMETRY=<path> 时启用）。
 * 只读 v->brk_ptr / SYS_BRK；负 a0 相位哨兵 -1/-2/-3 不改变 guest 状态
 * （原语义走 else 返回 brk_ptr）。不带 TRV_VM_TELEMETRY 时行为逐字节不变。 */
static int trv_tele_on = 0;
static long long trv_tele_phase[3];
static int trv_tele_seen[3];
static long long trv_tele_peak = 0;

/* ---------------- ISA 常量 ---------------- */
#define XLEN CVM_DEFAULT_XLEN             /* 由 isa/targets 生成的默认目标配置 */
#define NREG CVM_DEFAULT_NREG             /* 同上 */
#define WORD_TRYTES CVM_DEFAULT_WORD_TRYTES
#define MEMSZ (64u << 20)
_Static_assert(CVM_DEFAULT_XLEN == 40, "CVM engine currently only implements 40-trit data path");
_Static_assert(CVM_DEFAULT_WORD_TRYTES == CVM_DEFAULT_XLEN / 5, "word trytes must equal xlen/5");
_Static_assert(CVM_DEFAULT_NREG == 32, "CVM engine currently only implements 32-register data path");
/* ---- T11 AMP：共享页窗口 + 邮箱参数（与 vm/trirv_vm.py 逐常量一致）----
 * 共享窗在地址空间顶部，guest 以保留符号 __amp_shared 引用；
 * 调度 = 单步协作轮转 + 步间窗口同步（顺序一致性由调度器保证）。 */
#define AMP_SHARED_BASE (((int)MEMSZ) - 64)
#define AMP_SHARED_SZ   64
#define AMP_MBOX_SLOTS  8
#define AMP_MSG_MAX     64
#define AMP_MAX_CORES   8
typedef struct {
    int ncores;
    int head[AMP_MAX_CORES], count[AMP_MAX_CORES];
    int src[AMP_MAX_CORES][AMP_MBOX_SLOTS];
    int len[AMP_MAX_CORES][AMP_MBOX_SLOTS];
    uint8_t data[AMP_MAX_CORES][AMP_MBOX_SLOTS][AMP_MSG_MAX];
    uint8_t shared[AMP_SHARED_SZ];
    /* ADR-23①：mrecvw 挂起位（msend 唤醒）+ 核反引用（mipi 置位；VM 类型
     * 后定义，存 void* 用处强转）+ 全体阻塞死锁旗 */
    int blocked[AMP_MAX_CORES];
    int deadlocked;
    void *cores[AMP_MAX_CORES];
} AmpHub;
/* ---- Zicsr + 特权最小集常量（对齐 trirv_isa.CSR）---- */
#define CSR_MSTATUS  CVM_CSR_MSTATUS
#define CSR_MIE      CVM_CSR_MIE
#define CSR_MTVEC    CVM_CSR_MTVEC
#define CSR_MSCRATCH CVM_CSR_MSCRATCH
#define CSR_MEPC     CVM_CSR_MEPC
#define CSR_MCAUSE   CVM_CSR_MCAUSE
#define CSR_MTVAL    CVM_CSR_MTVAL
#define CSR_MIP      CVM_CSR_MIP
/* ADR-24（批次 5）：CLINT 模型定时器（高区 2187+630=2817 / 2187+631=2818） */
#define CSR_MCYCLE   CVM_CSR_MCYCLE
#define CSR_MINSTRET CVM_CSR_MINSTRET
#define CSR_TIME     CVM_CSR_TIME
#define CSR_CYCLE    CVM_CSR_CYCLE
#define CSR_INSTRET  CVM_CSR_INSTRET
#define CSR_MTIME    CVM_CSR_MTIME
#define CSR_MTIMECMP CVM_CSR_MTIMECMP
#define CSR_MISA     CVM_CSR_MISA
#define MSTATUS_MIE      (1<<3)
#define MSTATUS_MPIE     (1<<4)
#define MSTATUS_MPP_SH   11
#define CAUSE_ILLEGAL    2
#define CAUSE_ECALL_U    11
#define CAUSE_BREAKPOINT 3
/* CAUSE_MTIMER = (1<<63)|7，放于 __int128，用宏构造 */
#define CAUSE_MTIMER_LO  7
/* ADR-23①：CAUSE_MSI = (1<<63)|3（机器软件中断，与断点异常 3 靠 bit63 区分） */
#define CAUSE_MSI_LO     3
#define MIP_MTIP         (1<<7)     /* mip 中的机器定时器中断挂起位 */
#define NCSR 900                    /* CSR 索引上限（最大地址 836） */
/* ADR-64：CSR 地址的 4320D 拓扑域（ISA 语义层/原生三进制）。
 * 原始域 2×3^7=4374=6×729（6 轴×T⁶）；每轴 6!=720 个有效信息轨道，
 * 轴内偏移 720..728 共 9 个、6×9=54 个 ECC 拓扑冗余（|(C₃)³⋊C₂|）。
 * 有效地址 6×720=4320；标准 0..4095 不落空洞。
 * 本层是原生三进制语义地址校验，不涉及 2b/t 物理层（每 trit 2 bit，
 * 8 trit=16 bit，00/01/10 合法、11 非法；硬核/RTL 未实现）；当前 VM 是
 * 软核执行载体，走 base-243，未建模 2b/t，也不实现 11 陷阱。 */
#define CVM_CSR_AXIS_SPAN 729
#define CVM_CSR_VALID_PER_AXIS 720
#define CVM_CSR_RAW_SPACE 4374
#define CVM_CSR_SPACE 4320
static inline int csr_topology_ok(__uint128_t a){
    return a<CVM_CSR_RAW_SPACE && (a%CVM_CSR_AXIS_SPAN)<CVM_CSR_VALID_PER_AXIS;
}

static __uint128_t POW3[XLEN + 6]; /* 3^i, i=0..XLEN+5 */
static __uint128_t MOD_X, HALF_X;  /* 3^40, (3^40-1)/2 */
static void init_consts(void) {
    POW3[0] = 1;
    for (int i = 1; i <= XLEN + 5; i++) POW3[i] = POW3[i-1] * 3;
    MOD_X = POW3[XLEN];
    HALF_X = (MOD_X - 1) / 2;
}

static inline __int128_t s(__uint128_t v) {
    return (v > HALF_X) ? (__int128_t)(v - MOD_X) : (__int128_t)v;
}

/* ===== 无除法器原语（本轮）：全程移位/比较/减法，零硬件除法指令 =====
 * MOD_X = 3^40 < 2^64。以下各处幅值均不溢出 uint128：
 *   - umod_M: r < MOD_X < 2^64 → r<<1 < 2^65；
 *   - divmod_word: 幅值 |a|,|b| < MOD_X < 2^64，余数 r < ub → r<<1 < 2^65。 */

/* 任意 uint128 对 3^40 取模：逐位折叠（127 步，零除法）。
 * 只在 u()/store_word 的防御性慢路径调用（正常值已在 [0,MOD_X) 内直接返回）。 */
static inline __uint128_t umod_M(__uint128_t x) {
    __uint128_t r = 0;
    for (int i = 127; i >= 0; i--) {
        r = (r << 1) | ((x >> i) & 1);
        if (r >= MOD_X) r -= MOD_X;
    }
    return r;
}

/* 移位量取模 3^7=2187：拆成 64 位高低半，2^64 mod 2187 = 619。
 * 全程 uint64 % 常量（编译为乘法逆元 mulhi），避免 __uint128 % int 的库调用。 */
static inline uint64_t umod2187(__uint128_t x) {
    uint64_t hi = (uint64_t)(x >> 64), lo = (uint64_t)x;
    uint64_t r = (hi % 2187) * 619u % 2187;
    return (r + lo % 2187) % 2187;
}

/* 40-trit 有符号字除法：商与余数，向零取整（对齐 Python // 与 C / 的截断语义）。
 * 快路径：宿主 128 位整数除法（macOS/arm64 clang 展开为内联指令序列而非
 * __udivti3 库调用，实测 ~0.7ns/div，对比旧 72 轮恢复除法 198ns）。
 * 宿主只有二进制容器 —— 除法取的是【二进制幅值】的商，这与三进制语义
 * 并不冲突：DIV 的定义是"被除数 trit 串的数值 ÷ 除数 trit 串的数值，
 * 商向零取整"，数值相等则商相等，与进制无关（数值是进制无关量）。
 * 换三值电路时替换为原 72 轮恢复除法即可（保留于 divmod_word_nodiv，
 * 供无 128 位除法的宿主编译时选择 TRIRV_NO_HW_DIV 使用）。
 * 余数符号跟随被除数，满足 a == q*b + r。b==0 时商余数均为 0。 */
static inline void divmod_word_nodiv(__int128_t a, __int128_t b,
                                     __int128_t *qo, __int128_t *ro) {
    int qneg = (a < 0) ^ (b < 0);
    __uint128_t ua = a < 0 ? (__uint128_t)(-(a + 1)) + 1 : (__uint128_t)a;
    __uint128_t ub = b < 0 ? (__uint128_t)(-(b + 1)) + 1 : (__uint128_t)b;
    __uint128_t q = 0, r = 0;
    for (int i = 71; i >= 0; i--) {       /* 幅值 < 3^40 < 2^64，72 轮保守覆盖 */
        r = (r << 1) | ((ua >> i) & 1);
        if (r >= ub) { r -= ub; q |= (__uint128_t)1 << i; }
    }
    if (qo) *qo = qneg ? -(__int128_t)q : (__int128_t)q;
    if (ro) *ro = (a < 0) ? -(__int128_t)r : (__int128_t)r;  /* 余数符号随被除数 */
}
static inline void divmod_word(__int128_t a, __int128_t b,
                               __int128_t *qo, __int128_t *ro) {
    if (b == 0) { if (qo) *qo = 0; if (ro) *ro = 0; return; }
#ifdef TRIRV_NO_HW_DIV
    divmod_word_nodiv(a, b, qo, ro);
    return;
#else
    int qneg = (a < 0) ^ (b < 0);
    __uint128_t ua = a < 0 ? (__uint128_t)(-(a + 1)) + 1 : (__uint128_t)a;
    __uint128_t ub = b < 0 ? (__uint128_t)(-(b + 1)) + 1 : (__uint128_t)b;
#ifdef TRIRV_ARITHFAST
    /* 双侧 <2^64 时商余均 <2^64，且 3^40 < 2^64，原生 64-bit 除法足够。 */
    if (__builtin_expect(ua <= (__uint128_t)UINT64_MAX &&
                         ub <= (__uint128_t)UINT64_MAX, 1)) {
        uint64_t q = (uint64_t)ua / (uint64_t)ub;
        uint64_t r = (uint64_t)ua % (uint64_t)ub;
        if (qo) *qo = qneg ? -(__int128_t)q : (__int128_t)q;
        if (ro) *ro = (a < 0) ? -(__int128_t)r : (__int128_t)r;
        return;
    }
#endif
    __uint128_t q = ua / ub, r = ua % ub;
    if (qo) *qo = qneg ? -(__int128_t)q : (__int128_t)q;
    if (ro) *ro = (a < 0) ? -(__int128_t)r : (__int128_t)r;
#endif
}

/* 有符号 -> 无符号（平衡三补码的数学模，对齐 Python from_signed_word）。
 * 快路径：正值且 <MOD_X 直接返回；负值且 >=-MOD_X 加 MOD_X。
 * 慢路径（溢出防御）：改走 umod_M 无除法取模，替换原 (__uint128_t)x % MOD_X。 */
static inline __uint128_t u(__int128_t x) {
    if (x >= 0) {
        __uint128_t ux = (__uint128_t)x;
        return ux < MOD_X ? ux : umod_M(ux);
    }
    if (x >= -(__int128_t)MOD_X) return (__uint128_t)(x + (__int128_t)MOD_X);
    __uint128_t mag = (__uint128_t)(-(x + 1)) + 1;   /* -x，防 INT128_MIN */
    __uint128_t m = umod_M(mag);
    return m ? MOD_X - m : 0;                         /* x mod MOD_X = MOD_X-(-x mod MOD_X) */
}
/* n-trit 立即数符号扩展为带符号值（可直接参与加法/跳转） */
static inline __int128_t sx(__uint128_t imm, int n) {
    __uint128_t mod = POW3[n], half = (mod - 1) / 2;
    return (imm > half) ? (__int128_t)imm - (__int128_t)mod : (__int128_t)imm;
}

static inline uint32_t field(uint32_t v, int lo, int hi) {
    uint32_t div = 1, mod = 1;
    for (int i = 0; i < lo; i++) div *= 3;
    for (int i = 0; i <= hi - lo; i++) mod *= 3;
    return (v / div) % mod;
}

/* ---------------- 指令枚举（与 Python INST 名一一对应） ---------------- */
typedef enum {
    OP_ADD, OP_SUB, OP_SLL, OP_SLT, OP_SLTU, OP_XOR, OP_SRL, OP_SRA, OP_OR, OP_AND,
    OP_MUL, OP_DIV, OP_REM, OP_MULH, OP_MULHSU, OP_MULHU, OP_DIVU, OP_REMU,
    OP_ADDI, OP_SLTI, OP_SLTIU, OP_XORI, OP_ORI, OP_ANDI, OP_SLLI, OP_SRLI, OP_SRAI,
    OP_LB, OP_LH, OP_LW, OP_LBU, OP_LHU, OP_LW4,
    OP_SB, OP_SH, OP_SW, OP_SW4,
    OP_BEQ, OP_BNE, OP_BLT, OP_BGE, OP_BLTU, OP_BGEU,
    OP_JAL, OP_JALR, OP_LUI, OP_AUIPC, OP_ECALL, OP_EBREAK, OP_FENCE,
    OP_TMIN, OP_TMAX, OP_TNOT, OP_TAND, OP_TOR, OP_TNEG,
    OP_TSEXT,
    OP_TPACK, OP_TUNPACK,
    /* Zicsr + 特权最小集 */
    OP_CSRRW, OP_CSRRS, OP_CSRRC, OP_CSRRWI, OP_CSRRSI, OP_CSRRCI,
    OP_MRET, OP_WFI,
    /* A 扩展：LR/SC + AMO */
    OP_LRW, OP_SCw, OP_AMOADD, OP_AMOSWAP, OP_AMOAND, OP_AMOOR, OP_AMOXOR,
    OP_AMOMIN, OP_AMOMAX, OP_AMOMINU, OP_AMOMAXU,
    /* F 扩展（P2）：浮点算术/边界/比较/转换 */
    OP_FADD, OP_FSUB, OP_FMUL, OP_FDIV, OP_FSQRT,
    OP_FLW, OP_FSW, OP_FCVTW, OP_FCVTW_T, OP_FCVTF,
    OP_FEQ, OP_FLT, OP_FLE,
    OP_FMA,                        /* ADR-63 长指令 FMA（opcode 26/class 0） */
    OP_NOP,
    OP_ILLEGAL,                    /* ADR-35：未定义编码→CAUSE_ILLEGAL 陷入（不再 NOP 跳过） */
    OP_LIT0, OP_LIT1, OP_LIT2,     /* T-LIT（opcode 22）：Post 文字运算，§6.1 */
    OP_TC,                         /* TC 压缩（opcode 23）：15-trit 短格式执行 */
    /* CSR 高区（ADR-06）：地址=imm7+2187，执行时归一化为低区枚举 */
    OP_CSRRW_H, OP_CSRRS_H, OP_CSRRC_H, OP_CSRRWI_H, OP_CSRRSI_H, OP_CSRRCI_H,
    OP_NOPRUN                     /* 仅 TRIRV_NOPRUN 构建：加载期折叠的 NOP 段 */
} Op;

typedef struct { uint8_t op, funct, funct2; char fmt; Op code; } InstDef;
/* 严格镜像 trirv_isa.INST 的顺序与编码 */
static const InstDef IDEFS[] = {
    {0,0,0,'R',OP_ADD},{0,0,1,'R',OP_SUB},{0,1,0,'R',OP_SLL},
    {0,1,1,'R',OP_SLT},{0,1,2,'R',OP_SLTU},{0,2,0,'R',OP_XOR},
    {0,2,1,'R',OP_SRL},{0,2,2,'R',OP_SRA},{0,3,0,'R',OP_OR},{0,3,1,'R',OP_AND},
    {13,0,0,'R',OP_MUL},{13,1,0,'R',OP_MULH},{13,2,0,'R',OP_MULHSU},{13,3,0,'R',OP_MULHU},
    {14,0,0,'R',OP_DIV},{14,1,0,'R',OP_DIVU},
    {15,0,0,'R',OP_REM},{15,1,0,'R',OP_REMU},
    {1,0,0,'I',OP_ADDI},{1,1,0,'I',OP_SLTI},{1,5,0,'I',OP_SLTIU},
    {1,2,0,'I',OP_XORI},{1,3,0,'I',OP_ORI},{1,6,0,'I',OP_ANDI},
    {1,4,0,'I',OP_SLLI},{1,7,0,'I',OP_SRLI},{1,8,0,'I',OP_SRAI},
    {2,0,0,'I',OP_LB},{2,1,0,'I',OP_LH},{2,2,0,'I',OP_LW},
    {2,3,0,'I',OP_LBU},{2,4,0,'I',OP_LHU},{2,5,0,'I',OP_LW4},
    {3,0,0,'S',OP_SB},{3,1,0,'S',OP_SH},{3,2,0,'S',OP_SW},{3,3,0,'S',OP_SW4},
    {4,0,0,'B',OP_BEQ},{4,1,0,'B',OP_BNE},{4,2,0,'B',OP_BLT},
    {4,3,0,'B',OP_BGE},{4,4,0,'B',OP_BLTU},{4,5,0,'B',OP_BGEU},
    {5,0,0,'J',OP_JAL},{6,0,0,'I',OP_JALR},{7,0,0,'U',OP_LUI},
    {8,0,0,'U',OP_AUIPC},{9,0,0,'I',OP_ECALL},{9,1,0,'I',OP_EBREAK},
    {10,0,0,'I',OP_FENCE},{10,1,0,'I',OP_FENCE},   /* FENCE.I（ADR-05）：空操作 */
    /* CSR 高区（ADR-06） */
    {9,2,0,'I',OP_CSRRW_H},{9,3,0,'I',OP_CSRRS_H},{9,4,0,'I',OP_CSRRC_H},
    {9,5,0,'I',OP_CSRRWI_H},{9,6,0,'I',OP_CSRRSI_H},{9,7,0,'I',OP_CSRRCI_H},
    {11,0,0,'R',OP_TMIN},{11,0,1,'R',OP_TMAX},{11,0,2,'R',OP_TNOT},
    {11,1,0,'R',OP_TAND},{11,1,1,'R',OP_TOR},{11,1,2,'R',OP_TNEG},
    {11,2,0,'R',OP_TSEXT},
    {12,0,0,'R',OP_TPACK},{12,0,1,'R',OP_TUNPACK},
    {22,0,0,'R',OP_LIT0},{22,1,0,'R',OP_LIT1},{22,2,0,'R',OP_LIT2},
    /* ZICSR opcode16: csr 号在 I-type imm7 字段 */
    {16,0,0,'I',OP_CSRRW},{16,1,0,'I',OP_CSRRS},{16,2,0,'I',OP_CSRRC},
    {16,3,0,'I',OP_CSRRWI},{16,4,0,'I',OP_CSRRSI},{16,5,0,'I',OP_CSRRCI},
    /* PRIV opcode17 */
    {17,0,0,'I',OP_MRET},{17,1,0,'I',OP_WFI},
    /* A 扩展 opcode18 (R-type) */
    {18,0,0,'R',OP_LRW},{18,0,1,'R',OP_SCw},
    {18,1,0,'R',OP_AMOADD},{18,1,1,'R',OP_AMOSWAP},{18,1,2,'R',OP_AMOAND},
    {18,1,3,'R',OP_AMOOR},{18,1,4,'R',OP_AMOXOR},{18,1,5,'R',OP_AMOMIN},{18,1,6,'R',OP_AMOMAX},
    {18,1,7,'R',OP_AMOMINU},{18,1,8,'R',OP_AMOMAXU},
    /* F 扩展（P2）：opcode 19 算术(R)、20 边界(I/S)、21 比较(R)。
     * funct2 对 R 型是档位(0=TF20,1=TF40)；对 I/S 型 t17..t19 是立即数一部分，
     * 档位编码进 funct（FLW/FSW 用 0/1/2/3，FCVT 用 5/7）。 */
    {19,0,1,'R',OP_FADD},{19,1,1,'R',OP_FSUB},{19,2,1,'R',OP_FMUL},
    {19,3,1,'R',OP_FDIV},{19,4,1,'R',OP_FSQRT},
    {19,0,0,'R',OP_FADD},{19,1,0,'R',OP_FSUB},{19,2,0,'R',OP_FMUL},
    {19,3,0,'R',OP_FDIV},{19,4,0,'R',OP_FSQRT},   /* TF20 同 opcode，档位由运行期 in->funct2 已定 */
    {20,1,0,'I',OP_FLW},{20,3,0,'S',OP_FSW},      /* TF40 */
    {20,0,0,'I',OP_FLW},{20,2,0,'S',OP_FSW},      /* TF20 */
    {20,5,0,'R',OP_FCVTW},{20,8,0,'R',OP_FCVTW_T},{20,7,0,'R',OP_FCVTF},
    {21,0,1,'R',OP_FEQ},{21,1,1,'R',OP_FLT},{21,2,1,'R',OP_FLE},
    {21,0,0,'R',OP_FEQ},{21,1,0,'R',OP_FLT},{21,2,0,'R',OP_FLE},  /* P3: TF20 比较档 */
    /* ADR-63 长指令 FMA（opcode 26/class 0，40 trit）：IDEFS 登记供 ITAB 覆盖锁
     * 审计；20-trit decode_one 在 opc==26 处直接返回 OP_ILLEGAL，实际长解码走
     * decode_long()。行三元组 (26,var,prec) 与 isa.INST/ITAB 对齐。 */
    {26,0,0,'L',OP_FMA},{26,0,1,'L',OP_FMA},{26,1,0,'L',OP_FMA},{26,1,1,'L',OP_FMA},
    {26,2,0,'L',OP_FMA},{26,2,1,'L',OP_FMA},{26,3,0,'L',OP_FMA},{26,3,1,'L',OP_FMA},
};
#define NIDEFS (sizeof(IDEFS)/sizeof(IDEFS[0]))

/* 预译码指令：imm_s=带符号立即数（加法/跳转用），imm_u=无符号位模式（按位/LUI 用）
 * target=分支/跳转的绝对 tryte 地址（加载时预计算 (oldpc+imm)*4），运行时零加法。
 * PC 按 tryte 编址：指令 i 地址 = 4*i；立即数仍是"指令槽偏移"，故目标地址 = 槽目标*4。*/
typedef struct {
    Op op;
    uint8_t rd, rs1, rs2;
    uint8_t funct2;                    /* R 型档位/子码（F 扩展用 0=TF20,1=TF40） */
    uint8_t rs3;                       /* ADR-63 FMA 第三源 freg */
    uint8_t fma_var;                   /* 0..3 = FMADD/FMSUB/FNMSUB/FNMADD */
    uint8_t fma_rm;                    /* 0..4 = RNE/RTZ/RDN/RUP/RMM */
    uint8_t fma_prec;                  /* 0=TF20, 1=TF40 */
    uint8_t nslots;                    /* 槽制占用槽数：短指令 1，长指令 2 */
    __int128_t imm_s;
    __uint128_t imm_u;
    __uint128_t imm_raw;
    int target;
} Inst;

/* PC 相对分支/跳转（目标可在加载时确定；JALR 目标是运行时寄存器，排除） */
static inline int is_pcrel(Op op){
    return (op>=OP_BEQ && op<=OP_BGEU) || op==OP_JAL;
}

static Inst decode_one(uint32_t raw) {
    uint32_t opc=field(raw,0,2), rd=field(raw,3,6), fc=field(raw,7,8);   /* 4-trit：x0-x31 */
    uint32_t rs1=field(raw,9,12), rs2=field(raw,13,16), f2=field(raw,17,19); /* 4-trit：x0-x31 */
    Inst in; memset(&in,0,sizeof(in));
    in.nslots = 1;
    in.rd=rd; in.rs1=rs1; in.rs2=rs2; in.funct2=(uint8_t)f2; in.op=OP_NOP;
    if(opc==26){ in.op=OP_ILLEGAL; return in; }  /* ADR-63：长指令不得按 20-trit 短解码 */
    const InstDef *d=NULL;
    for (size_t i=0;i<NIDEFS;i++) {
        const InstDef *e=&IDEFS[i];
        if (e->op!=opc) continue;
        if (e->fmt=='U'||e->fmt=='J') { d=e; break; }
        if (e->funct!=fc) continue;
        if (e->fmt=='R' && e->funct2!=f2) continue;
        d=e; break;
    }
    if (opc == 23) {  /* TC 压缩（T10c 立基，T10e v2 语义）：
                         sf0 双寄存器（t5-7=rd_s, t8-10=rs1_s, t11-14=imm4），
                         其余子格式（t5-7=r_s, t8-14=imm7）。 */
        in.op = OP_TC;
        in.funct2 = (uint8_t)field(raw, 3, 4);  /* 子格式 */
        if (in.funct2 > 5) {                   /* D-07：仅 sf0..5 合法 */
            in.op = OP_ILLEGAL;
            return in;
        }
        in.rd = field(raw, 5, 7);               /* rd_s / r_s */
        if (in.funct2 == 0) {                   /* C-ADDI v2：rs1_s 进 rs1 槽，imm4 进 imm */
            in.rs1 = (uint8_t)field(raw, 8, 10);     /* rs1_s（窗口索引） */
            in.imm_s = sx(field(raw, 11, 14), 4);    /* imm4 ±40 */
        } else if (in.funct2 == 5) {            /* C-J/C-JAL（ADR-03）：rd=link，imm9=tryte/槽距 */
            in.rd = (uint8_t)field(raw, 5, 5);       /* link 0/1 */
            in.imm_s = sx(field(raw, 6, 14), 9);     /* imm9 ±9841 */
        } else {
            in.rs1 = 0;
            in.imm_s = sx(field(raw, 8, 14), 7);     /* off7 / delta7 */
        }
        in.imm_u = in.imm_s;
        return in;
    }
    if(!d){ in.op=OP_ILLEGAL; return in; }   /* ADR-35：未定义编码不再伪装 NOP */
    /* ADR-35 补口（审计 2026-11-24）：rd 作寄存器的格式（R/I/U/J）字段 4 trit
     * 可取 0..80，越 32 界 → 非法指令陷入。审计实证：rd=40 静默写 freg[8]，
     * ≥64 写浮点常量/mem 头。B/S 的 rd 槽是立即数片段（exec 侧 rs1/rs2 钳制
     * 已覆盖），U/J 的 rs1/rs2 亦为立即数片段——均不在本检查范围。 */
    if(rd>=NREG&&(d->fmt=='R'||d->fmt=='I'||d->fmt=='U'||d->fmt=='J')){
        in.op=OP_ILLEGAL; return in;
    }
    /* D-07：合法寄存器字段的保留码（>=NREG）同样非法。
     * I 的 rs2、S/B 的 rd、U/J 的 rs1/rs2 是立即数片段；CSR 立即数版
     * （CSR?I）的 rs1 是 uimm；ECALL/EBREAK/FENCE/MRET/WFI 不用 rs1 寄存器。 */
    int rs1_is_reg=(d->fmt=='R'||d->fmt=='S'||d->fmt=='B');
    if(d->fmt=='I'){
        switch(d->code){
            case OP_ECALL:case OP_EBREAK:case OP_FENCE:case OP_MRET:case OP_WFI:
            case OP_CSRRWI:case OP_CSRRSI:case OP_CSRRCI:
            case OP_CSRRWI_H:case OP_CSRRSI_H:case OP_CSRRCI_H:
                break;
            default: rs1_is_reg=1; break;
        }
    }
    if((rs1_is_reg&&rs1>=NREG)||
       ((d->fmt=='R'||d->fmt=='S'||d->fmt=='B')&&rs2>=NREG)){
        in.op=OP_ILLEGAL; return in;
    }
    in.op=d->code;
    __uint128_t immraw;
    if(d->fmt=='U'||d->fmt=='J') immraw=field(raw,7,19);
    else if(d->fmt=='I') immraw=field(raw,13,19);
    else { uint32_t lo=field(raw,3,6),hi=field(raw,17,19); immraw=hi*81+lo; }
    int nbits=(d->fmt=='U'||d->fmt=='J')?13:7;
    in.imm_s=sx(immraw,nbits);
    in.imm_u=u(in.imm_s);              /* = sign_extend_imm(imm) % MOD，按位运算用 */
    in.imm_raw=immraw;                 /* 原始字段，LUI 用（Python LUI 用未扩展的 imm） */
    return in;
}

/* ADR-63 长指令（40 trit）字段读取：与 isa.py 的 3^lo 加权同口径。 */
static inline uint32_t field128(__uint128_t v, int lo, int hi) {
    __uint128_t p = 1, m = 1;
    for (int i = 0; i < lo; i++) p *= 3;
    for (int i = 0; i <= hi - lo; i++) m *= 3;
    return (uint32_t)((v / p) % m);
}

/* opcode 26 / class 0 FMA：解码为 OP_FMA；保留字段/寄存器非法 → OP_ILLEGAL。
 * nslots 恒为 2（即使非法，槽制 PC 也要跨过完整 8 tryte 长指令）。 */
static Inst decode_long(__uint128_t raw) {
    Inst in; memset(&in,0,sizeof(in));
    in.nslots = 2;
    in.op = OP_ILLEGAL;
    if (field128(raw, 0, 2) != 26) return in;
    if (field128(raw, 3, 5) != 0) return in;
    uint32_t rd = field128(raw, 6, 9), rs1 = field128(raw, 10, 13);
    uint32_t rs2 = field128(raw, 14, 17), rs3 = field128(raw, 18, 21);
    uint32_t var = field128(raw, 22, 23), rm = field128(raw, 24, 25);
    uint32_t prec = field128(raw, 26, 26);
    if (rd >= NREG || rs1 >= NREG || rs2 >= NREG || rs3 >= NREG) return in;
    if (var > 3 || rm > 4 || prec > 1) return in;
    if (field128(raw, 27, 39) != 0) return in;
    in.op = OP_FMA;
    in.rd = (uint8_t)rd; in.rs1 = (uint8_t)rs1;
    in.rs2 = (uint8_t)rs2; in.rs3 = (uint8_t)rs3;
    in.fma_var = (uint8_t)var; in.fma_rm = (uint8_t)rm; in.fma_prec = (uint8_t)prec;
    return in;
}

/* ---------------- VM ---------------- */
/* SMP 共享内存同步：OpenMP 多实例共享一个 SharedSync + 一段公共 mem。
 * lock 用 GCC __atomic 自旋锁；version 在每次成功 store/AMO 后 ++，
 * 供 LR/SC 检测保留是否被其他核破坏（SC 要求 version 未变）。 */
typedef struct SharedSync {
    volatile int lock;
    uint64_t version;
} SharedSync;
static inline void sh_lock(SharedSync *s){
    while(__atomic_test_and_set(&s->lock,__ATOMIC_ACQUIRE)){ }
}
static inline void sh_unlock(SharedSync *s){
    __atomic_clear(&s->lock,__ATOMIC_RELEASE);
}

typedef struct {
    __uint128_t reg[NREG];
    /* F 扩展（P2）：f0..f31 存 TF40 的 40-trit raw（分离表示无损打包）。
     * 裸 double 会把指数卡在 3^646；raw 打包全阶码无损，算术时 decompose 出 mant/exp3。 */
    __uint128_t freg[32];
    TFFmt tf;                          /* TF40 格式常量（init 时填） */
    TFFmt tf20;                        /* P3: TF20 格式常量（档位由 funct2 选） */
    uint8_t mem[MEMSZ];
    Inst *prog; int nprog;
    int pc_;
    uint8_t *stdin_data; size_t stdin_len, stdin_pos;
    uint8_t *output; size_t out_len, out_cap;
    int halted;
    long steps;
    __int128_t exit_code;
    __int128_t brk_ptr, heap_base, mmap_ptr, stack_limit;
    __int128_t clock_sec, clock_nsec;   /* 分存秒/纳秒，避免 clock_ns/1e9 的 128 位除法 */
    uint32_t rng_state;
    int next_fd;
    /* guest fd 快照表：host fd 直接作为 guest fd，snapshot/resume 需重开并恢复偏移 */
#define VM_FD_MAX 64
    struct { int used, fd, flags, mode; char path[512]; } fds[VM_FD_MAX];
    /* Zicsr + 特权态 */
    int priv;                           /* 0=U, 3=M；复位为 M */
    __uint128_t csr[NCSR];              /* CSR 寄存器文件（按地址索引） */
    int irq_timer;                      /* 定时器中断挂起（供固件/测试注入） */
    int irq_mipi;                       /* ADR-23①：核间软中断挂起（mipi 5014 置位） */
    __uint128_t mtimecmp;               /* ADR-24：CLINT deadline（0 装置=未武装） */
    __uint128_t mcycle_off, minstret_off; /* D-05 标准计数器写入偏移（相对 steps） */
    /* A 扩展：LR/SC 保留集 + 共享内存多核模式 */
    __int128_t lr_addr;                 /* 保留地址（-1=无） */
    int lr_valid;                       /* 保留有效性 */
    uint64_t lr_version;                /* LR 时的内存版本号，SC 检查未被他核改动 */
    int shared;                         /* 1=多实例共享同一 mem（SMP 原子性验证） */
    uint8_t *mem_ref;                   /* 共享时指向公共 buffer；否则指向自身 mem */
    struct SharedSync *sync;            /* 共享锁 + 内存版本号（所有核指向同一结构） */
    /* ---- T11 AMP：核号 + 邮箱枢纽（单实例 core_id=0, amp=NULL）---- */
    int core_id;
    AmpHub *amp;
    /* ---- TRV2 流制引擎（B1①）：offs = 流序指令 tryte 偏移表（哨兵尾项）---- */
    int packed;
    int *offs;
    int slot_hint;          /* 顺序执行快路径：上一条取指序号 */
    /* ---- 3b.4 pc→si 直接映射缓存：取指与 JALR 目标校验共用，bisect 回退。
     * fib 类递归的 JAL/JALR 目标恒非顺序，slot_hint 必然脱靶——不缓存的
     * 代价是每次跳转 log2(n) 二分。dc[i].pc=-1 = 空项（pc=-1 永非真目标）。 */
    struct { int pc; int si; } *dc;
    unsigned dc_mask;       /* 2^k-1；dc==NULL = 禁用（TRV1 槽制路径不用） */
} VM;

/* ---------------- guest 级调试器（TRV_DBG） ----------------
 * 只在 TRV_DBG=1 / TRV_BREAK_AT / TRV_BREAK_PC 时激活；默认零开销
 * （NEXT 只多一次 predictable 分支）。命令走 /dev/tty，或
 * TRV_DBG_CMDS="c;s 10;r;c" 脚本；不占用 guest stdin。 */
typedef struct {
    int on, halt;
    long break_at;             /* -1 = 无 */
    long stop_at;              /* -1 = 无；到点 SIGSTOP，供 lldb attach */
    long steps_left;           /* >0 = 单步剩余；-1 = continue */
    int bp[32];
    int nbp;
    int tty_tried;
    FILE *tty;
    char *script;
} DbgState;
static DbgState g_dbg;
static VM *volatile g_dbg_vm;   /* lldb attach 时可 p *g_dbg_vm */

static int dbg_parse_addr(const char *s)
{
    char *e = NULL;
    unsigned long v = strtoul(s, &e, 0);
    return (e && e != s) ? (int)v : -1;
}

static uint64_t dbg_mem_sig(VM *v)
{
    uint64_t h = 1469598103934665603ULL;
    size_t i;
    for (i = 0; i < MEMSZ; i++) {
        h ^= v->mem_ref[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void dbg_dump_regs(VM *v)
{
    int i;
    fprintf(stderr, "[dbg] pc=%d next=%d steps=%ld sp=%llu ra=%llu\n",
            v->pc_, v->pc_, v->steps,
            (unsigned long long)v->reg[2], (unsigned long long)v->reg[1]);
    for (i = 0; i < 32; i++)
        fprintf(stderr, "%sx%-2d=%llu", (i % 8) ? " " : "  ", i,
                (unsigned long long)v->reg[i]);
    fprintf(stderr, "\n");
}

static void dbg_dump_mem(VM *v, int addr, int len)
{
    int i;
    if (addr < 0 || len < 0 || addr + len > MEMSZ) {
        fprintf(stderr, "[dbg] bad range\n");
        return;
    }
    for (i = 0; i < len; i++) {
        if ((i % 16) == 0) fprintf(stderr, "\n  %06x:", addr + i);
        fprintf(stderr, " %02x", v->mem_ref[addr + i]);
    }
    fprintf(stderr, "\n");
}

static char *dbg_next_line(void)
{
    static char buf[256];
    if (g_dbg.script) {
        static char *save;
        char *tok = strtok_r(g_dbg.script, ";", &save);
        g_dbg.script = save;       /* strtok_r 返回的 save 作为下一轮起点 */
        return tok;
    }
    if (!g_dbg.tty_tried) {
        g_dbg.tty_tried = 1;
        g_dbg.tty = fopen("/dev/tty", "r+");
    }
    if (!g_dbg.tty) return NULL;
    fprintf(stderr, "(trirv-dbg) ");
    fflush(stderr);
    return fgets(buf, sizeof buf, g_dbg.tty);
}

static void dbg_prompt(VM *v, Inst *in, int oldpc)
{
    char *line;
    fprintf(stderr, "\n[dbg] break pc=%d next=%d steps=%ld op=%d rd=%d rs1=%d rs2=%d imm=%lld\n",
            oldpc, v->pc_, v->steps, (int)in->op, in->rd, in->rs1, in->rs2,
            (long long)in->imm_s);
    dbg_dump_regs(v);
    fprintf(stderr, "[dbg] mem_sig=%016llx\n", (unsigned long long)dbg_mem_sig(v));
    for (;;) {
        line = dbg_next_line();
        if (!line) {                 /* 无 tty/脚本：默认继续 */
            g_dbg.steps_left = -1;
            return;
        }
        while (*line == ' ' || *line == '\t') line++;
        if (*line == 'c' || *line == '\n') {
            g_dbg.steps_left = -1;
            return;
        }
        if (*line == 's') {
            int n = 1;
            if (line[1]) n = atoi(line + 1);
            g_dbg.steps_left = n > 0 ? n : 1;
            return;
        }
        if (*line == 'r') { dbg_dump_regs(v); continue; }
        if (*line == 'p') {
            fprintf(stderr, "[dbg] pc=%d steps=%ld\n", oldpc, v->steps);
            continue;
        }
        if (*line == 'm') {
            int a = 0, n = 16;
            sscanf(line + 1, "%d %d", &a, &n);
            dbg_dump_mem(v, a, n);
            continue;
        }
        if (*line == 'b') {
            int a = dbg_parse_addr(line + 1);
            if (a >= 0 && g_dbg.nbp < (int)(sizeof g_dbg.bp / sizeof g_dbg.bp[0]))
                g_dbg.bp[g_dbg.nbp++] = a;
            continue;
        }
        if (*line == 'd') {
            int a = dbg_parse_addr(line + 1), i;
            for (i = 0; i < g_dbg.nbp; i++)
                if (g_dbg.bp[i] == a) {
                    g_dbg.bp[i] = g_dbg.bp[--g_dbg.nbp];
                    break;
                }
            continue;
        }
        if (*line == 'q') {
            v->halted = 1;
            v->exit_code = 125;
            g_dbg.halt = 1;
            return;
        }
        if (*line == 'h' || *line == '?') {
            fprintf(stderr, "[dbg] c=continue s[n]=step r=regs p=pc m addr len "
                            "b addr d addr q=quit\n");
            continue;
        }
    }
}

static void dbg_init(void)
{
    const char *e = getenv("TRV_DBG");
    const char *ba = getenv("TRV_BREAK_AT");
    const char *bp = getenv("TRV_BREAK_PC");
    const char *sa = getenv("TRV_STOP_AT");
    const char *cmds = getenv("TRV_DBG_CMDS");
    g_dbg.break_at = -1;
    g_dbg.stop_at = -1;
    g_dbg.steps_left = -1;
    if (e && *e && *e != '0') g_dbg.on = 1;
    if (ba && *ba) { g_dbg.break_at = atol(ba); g_dbg.on = 1; }
    if (sa && *sa) { g_dbg.stop_at = atol(sa); g_dbg.on = 1; }
    if (bp && *bp) {
        char *tmp = strdup(bp), *tok, *save = NULL;
        for (tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            int a = dbg_parse_addr(tok);
            if (a >= 0 && g_dbg.nbp < (int)(sizeof g_dbg.bp / sizeof g_dbg.bp[0]))
                g_dbg.bp[g_dbg.nbp++] = a;
        }
        free(tmp);
        g_dbg.on = 1;
    }
    if (cmds && *cmds) { g_dbg.script = strdup(cmds); g_dbg.on = 1; }
}

static inline __uint128_t load_word(VM *v, __int128_t addr);
static long trv_rcatch_pc = -1;   /* TRV_REALLOC_CATCH：拦截入口 pc，x10<0x1000 时停机 dump 栈 */
static void trv_rcatch_init(void){ const char *e = getenv("TRV_REALLOC_CATCH"); trv_rcatch_pc = e ? atol(e) : -1; }
static void trv_rcatch_dump(VM *v, int pc){
    long p = (long)v->reg[10], n = (long)v->reg[11];
    { const char *fh = getenv("TRV_FH_ADDR");
      if (fh) { long fa = atol(fh); __uint128_t fval = load_word(v, fa);
        fprintf(stderr,"[FH] step=%ld FH@%ld=%lld mem[0]=%lld mem[8]=%lld mem[16]=%lld mem[24]=%lld\n",
            v->steps, fa, (long long)fval, (long long)load_word(v,0), (long long)load_word(v,8),
            (long long)load_word(v,16), (long long)load_word(v,24)); } }
    if (p != 0 && p < 0x1000) {
        long fp = (long)v->reg[8];
        fprintf(stderr, "[RCATCH] step=%ld pc=%d p=%ld size=%ld ra=%lld sp=%lld fp=%ld\n",
                v->steps, pc, p, n, (long long)v->reg[1], (long long)v->reg[2], fp);
        for (int k = 0; k < 8 && fp > 0 && fp < (1<<24); k++) {
            __uint128_t sra = load_word(v, fp - 8), sfp = load_word(v, fp - 16);
            fprintf(stderr, "[RCATCH]   frame%d: saved_ra=%lld saved_fp=%lld\n", k, (long long)sra, (long long)sfp);
            long nf = (long)sfp; if (nf <= fp) break; fp = nf;
        }
        v->halted = 1; v->exit_code = 99;
    }
}
static void dbg_tick(VM *v, Inst *in, int oldpc)
{
    int i;
    if (trv_rcatch_pc >= 0 && oldpc == trv_rcatch_pc) { trv_rcatch_dump(v, oldpc); return; }
    { const char *jl = getenv("TRV_JAL_LOG");   /* 诊断：JAL/JALR 追踪（步窗 TRV_JAL_FROM/TO） */
      if (jl && v->steps >= atol(getenv("TRV_JAL_FROM")?getenv("TRV_JAL_FROM"):"0") && v->steps <= atol(getenv("TRV_JAL_TO")?getenv("TRV_JAL_TO"):"2250") && (in->op == OP_JAL || in->op == OP_JALR)) {
        long tgt = (long)(in->op == OP_JAL ? oldpc + (long)in->imm_s * 4 : (long)v->reg[in->rs1] + (long)in->imm_s);
        fprintf(stderr, "[JAL] step=%ld pc=%d -> %ld x10=%lld x1=%lld\n", v->steps, oldpc, tgt, (long long)v->reg[10], (long long)v->reg[1]);
      } }
    if (!g_dbg.on || g_dbg.halt) return;
    g_dbg_vm = v;
    if (g_dbg.stop_at >= 0 && v->steps == g_dbg.stop_at) {
        int sp = (int)v->reg[2];
        g_dbg.stop_at = -1;
        fprintf(stderr, "[dbg] SIGSTOP at steps=%ld pc=%d next=%d (lldb -p %d)\n",
                v->steps, oldpc, v->pc_, (int)getpid());
        fprintf(stderr, "[dbg] op=%d rd=%d rs1=%d rs2=%d imm=%lld brk=%lld/%lld out=%zu\n",
                (int)in->op, in->rd, in->rs1, in->rs2, (long long)in->imm_s,
                (long long)v->brk_ptr, (long long)v->heap_base, v->out_len);
        dbg_dump_regs(v);
        dbg_dump_mem(v, sp - 32, 64);
        fflush(stderr);
        raise(SIGSTOP);
    }
    if (g_dbg.break_at >= 0 && v->steps == g_dbg.break_at) {
        g_dbg.break_at = -1;
        dbg_prompt(v, in, oldpc);
        return;
    }
    for (i = 0; i < g_dbg.nbp; i++)
        if (g_dbg.bp[i] == oldpc) {
            dbg_prompt(v, in, oldpc);
            return;
        }
    if (g_dbg.steps_left > 0 && --g_dbg.steps_left == 0)
        dbg_prompt(v, in, oldpc);
}

#define DBG_TICK(v, in, pc) do { \
    if (__builtin_expect(g_dbg.on, 0)) dbg_tick((v), (in), (pc)); \
} while (0)

/* ---------------- VM 快照（TRV_SNAPSHOT_AT / TRV_RESUME） ----------------
 * 保存 guest 执行状态（寄存器/CSR/64MB 内存/输出/stdin）到磁盘，resume 时
 * 重新加载同一 TRV 镜像后覆盖状态，从断点继续。共享/AMP 模式拒绝。 */
static int host_open_flags(int g);
#define SNAP_MAGIC 0x545256534e415031ULL  /* "TRVSNP1" */
typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t nprog;
    uint64_t prog_sig;
    int64_t steps, exit_code;
    int32_t pc_, halted, priv, irq_timer, irq_mipi, next_fd;
    int32_t core_id, packed, slot_hint, lr_valid, shared;
    uint64_t rng_state, lr_version;
    __int128_t brk_ptr, heap_base, mmap_ptr, stack_limit;
    __int128_t clock_sec, clock_nsec, lr_addr;
    __uint128_t mtimecmp;
    __uint128_t mcycle_off, minstret_off;
    __uint128_t reg[NREG];
    __uint128_t freg[32];
    __uint128_t csr[NCSR];
    uint64_t out_len, out_cap, stdin_len, stdin_pos;
    int fd_count;
    struct {
        int fd, flags, mode;
        uint32_t path_len;
        uint64_t off;
        char path[512];
    } fds[VM_FD_MAX];
} SnapHdr;

static long g_snap_at = -1;
static const char *g_resume_path = NULL;

static uint64_t prog_sig(VM *v)
{
    uint64_t h = 1469598103934665603ULL;
    int i;
    for (i = 0; i < v->nprog; i++) {
        Inst *p = &v->prog[i];
        uint64_t w[5];
        w[0] = (uint64_t)p->op | ((uint64_t)p->rd << 8) | ((uint64_t)p->rs1 << 16) |
               ((uint64_t)p->rs2 << 24) | ((uint64_t)p->funct2 << 32);
        w[1] = (uint64_t)p->imm_s;
        w[2] = (uint64_t)(p->imm_s >> 64);
        w[3] = (uint64_t)p->target;
        w[4] = (uint64_t)p->rs3 | ((uint64_t)p->fma_var << 8) |
               ((uint64_t)p->fma_rm << 16) | ((uint64_t)p->fma_prec << 24) |
               ((uint64_t)p->nslots << 32);
        for (int k = 0; k < 5; k++) {
            h ^= w[k];
            h *= 1099511628211ULL;
        }
    }
    return h;
}

static int snap_save(VM *v, const char *path, Inst *in, int oldpc)
{
    SnapHdr h;
    FILE *f;
    if (v->shared || v->amp) {
        fprintf(stderr, "[snapshot] shared/AMP mode unsupported\n");
        return -1;
    }
    memset(&h, 0, sizeof h);
    h.magic = SNAP_MAGIC;
    h.version = 1;
    h.nprog = (uint32_t)v->nprog;
    h.prog_sig = prog_sig(v);
    h.steps = v->steps;
    h.exit_code = (int64_t)v->exit_code;
    h.pc_ = oldpc;                 /* 当前待执行指令，不是已推进的 next */
    h.halted = v->halted;
    h.priv = v->priv;
    h.irq_timer = v->irq_timer;
    h.irq_mipi = v->irq_mipi;
    h.next_fd = v->next_fd;
    h.core_id = v->core_id;
    h.packed = v->packed;
    h.slot_hint = v->slot_hint;
    h.lr_valid = v->lr_valid;
    h.shared = v->shared;
    h.rng_state = v->rng_state;
    h.lr_version = v->lr_version;
    h.brk_ptr = v->brk_ptr;
    h.heap_base = v->heap_base;
    h.mmap_ptr = v->mmap_ptr;
    h.stack_limit = v->stack_limit;
    h.clock_sec = v->clock_sec;
    h.clock_nsec = v->clock_nsec;
    h.lr_addr = v->lr_addr;
    h.mtimecmp = v->mtimecmp;
    h.mcycle_off = v->mcycle_off;
    h.minstret_off = v->minstret_off;
    memcpy(h.reg, v->reg, sizeof h.reg);
    memcpy(h.freg, v->freg, sizeof h.freg);
    memcpy(h.csr, v->csr, sizeof h.csr);
    h.out_len = v->out_len;
    h.out_cap = v->out_cap;
    h.stdin_len = v->stdin_len;
    h.stdin_pos = v->stdin_pos;
    h.fd_count = 0;
    for (int i = 0; i < VM_FD_MAX; i++) {
        if (!v->fds[i].used) continue;
        __int128_t off = lseek(v->fds[i].fd, 0, SEEK_CUR);
        h.fds[h.fd_count].fd = v->fds[i].fd;
        h.fds[h.fd_count].flags = v->fds[i].flags;
        h.fds[h.fd_count].mode = v->fds[i].mode;
        h.fds[h.fd_count].off = (off < 0) ? 0 : (uint64_t)off;
        h.fds[h.fd_count].path_len =
            (uint32_t)strlen(v->fds[i].path) + 1;
        strncpy(h.fds[h.fd_count].path, v->fds[i].path, 511);
        h.fds[h.fd_count].path[511] = 0;
        h.fd_count++;
    }

    f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "[snapshot] cannot write %s\n", path);
        return -1;
    }
    fwrite(&h, sizeof h, 1, f);
    fwrite(v->mem_ref, 1, MEMSZ, f);
    if (h.out_len) fwrite(v->output, 1, (size_t)h.out_len, f);
    if (h.stdin_len) fwrite(v->stdin_data, 1, (size_t)h.stdin_len, f);
    fclose(f);
    fprintf(stderr, "[snapshot] saved %s steps=%ld pc=%d op=%d rd=%d rs1=%d rs2=%d imm=%lld sp=%llu ra=%llu\n",
            path, v->steps, oldpc, in ? (int)in->op : -1,
            in ? in->rd : -1, in ? in->rs1 : -1, in ? in->rs2 : -1,
            in ? (long long)in->imm_s : 0,
            (unsigned long long)v->reg[2], (unsigned long long)v->reg[1]);
    return 0;
}

static int snap_load(VM *v, const char *path)
{
    SnapHdr h;
    FILE *f;
    if (v->shared || v->amp) {
        fprintf(stderr, "[snapshot] shared/AMP mode unsupported\n");
        return -1;
    }
    f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[snapshot] cannot read %s\n", path);
        return -1;
    }
    if (fread(&h, sizeof h, 1, f) != 1 || h.magic != SNAP_MAGIC || h.version != 1 ||
        h.nprog != (uint32_t)v->nprog || h.prog_sig != prog_sig(v)) {
        fprintf(stderr, "[snapshot] header/program mismatch: %s\n", path);
        fclose(f);
        return -1;
    }
    if (fread(v->mem_ref, 1, MEMSZ, f) != MEMSZ) {
        fprintf(stderr, "[snapshot] truncated memory\n");
        fclose(f);
        return -1;
    }
    free(v->output);
    v->output = NULL;
    v->out_cap = (size_t)h.out_cap;
    v->out_len = (size_t)h.out_len;
    if (v->out_cap) v->output = malloc(v->out_cap);
    if (v->out_len && v->output &&
        fread(v->output, 1, v->out_len, f) != v->out_len) {
        fprintf(stderr, "[snapshot] truncated output\n");
        fclose(f);
        return -1;
    }
    free(v->stdin_data);
    v->stdin_data = NULL;
    v->stdin_len = (size_t)h.stdin_len;
    v->stdin_pos = (size_t)h.stdin_pos;
    if (v->stdin_len) {
        v->stdin_data = malloc(v->stdin_len);
        if (!v->stdin_data || fread(v->stdin_data, 1, v->stdin_len, f) != v->stdin_len) {
            fprintf(stderr, "[snapshot] truncated stdin\n");
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    /* 恢复 guest 打开的文件：host fd 即 guest fd，重开后 dup2 回原编号并 seek。 */
    for (int fd = 3; fd < 256; fd++) close(fd);
    memset(v->fds, 0, sizeof v->fds);
    for (int i = 0; i < h.fd_count && i < VM_FD_MAX; i++) {
        int want = h.fds[i].fd;
        int fd = open(h.fds[i].path, host_open_flags(h.fds[i].flags),
                      h.fds[i].mode);
        if (fd < 0) {
            fprintf(stderr, "[snapshot] reopen failed: %s\n", h.fds[i].path);
            continue;
        }
        if (h.fds[i].off) lseek(fd, (off_t)h.fds[i].off, SEEK_SET);
        if (fd != want) {
            if (dup2(fd, want) < 0) {
                fprintf(stderr, "[snapshot] dup2 %d->%d failed\n", fd, want);
                close(fd);
                continue;
            }
            close(fd);
            fd = want;
        }
        v->fds[i].used = 1;
        v->fds[i].fd = fd;
        v->fds[i].flags = h.fds[i].flags;
        v->fds[i].mode = h.fds[i].mode;
        strncpy(v->fds[i].path, h.fds[i].path, 511);
        v->fds[i].path[511] = 0;
    }
    v->steps = (long)h.steps;
    v->exit_code = (__int128_t)h.exit_code;
    v->pc_ = h.pc_;
    v->halted = h.halted;
    v->priv = h.priv;
    v->irq_timer = h.irq_timer;
    v->irq_mipi = h.irq_mipi;
    v->next_fd = h.next_fd;
    v->core_id = h.core_id;
    v->packed = h.packed;
    v->slot_hint = -1;
    v->lr_valid = h.lr_valid;
    v->shared = h.shared;
    v->rng_state = h.rng_state;
    v->lr_version = h.lr_version;
    v->brk_ptr = h.brk_ptr;
    v->heap_base = h.heap_base;
    v->mmap_ptr = h.mmap_ptr;
    v->stack_limit = h.stack_limit;
    v->clock_sec = h.clock_sec;
    v->clock_nsec = h.clock_nsec;
    v->lr_addr = h.lr_addr;
    v->mtimecmp = h.mtimecmp;
    v->mcycle_off = h.mcycle_off;
    v->minstret_off = h.minstret_off;
    memcpy(v->reg, h.reg, sizeof v->reg);
    memcpy(v->freg, h.freg, sizeof v->freg);
    memcpy(v->csr, h.csr, sizeof v->csr);
    fprintf(stderr, "[snapshot] resumed %s steps=%ld pc=%d sp=%llu ra=%llu\n",
            path, v->steps, v->pc_,
            (unsigned long long)v->reg[2], (unsigned long long)v->reg[1]);
    return 0;
}

static void snap_init_env(void)
{
    const char *sa = getenv("TRV_SNAPSHOT_AT");
    const char *so = getenv("TRV_SNAPSHOT_OUT");
    const char *rs = getenv("TRV_RESUME");
    (void)so;
    if (sa && *sa) g_snap_at = atol(sa);
    if (rs && *rs) g_resume_path = rs;
}

#define SNAP_TICK(v, in, pc) do { \
    if (__builtin_expect(g_snap_at >= 0 && (v)->steps == g_snap_at, 0)) { \
        const char *p = getenv("TRV_SNAPSHOT_OUT"); \
        snap_save((v), (p && *p) ? p : "tmp/vm_snapshot.bin", (in), (pc)); \
        (v)->halted = 1; \
        (v)->exit_code = 124; \
        g_snap_at = -1; \
    } \
} while (0)

/* ---------------- 可选执行直方图（TRV_PROFILE） ----------------
 * 只在 -DTRV_PROFILE 构建中生效；生产 VM 不编译这些计数，热路径零改动。
 * 采集：op 计数（可 1/N 采样）、PC 直方图（1/4096 采样）、
 * SW→LW 紧邻同址对、ADD/SUB/ADDI 的 64-bit 拟合率。
 * 输出 TSV，默认 tmp/trivm_profile.tsv，可用 TRV_PROFILE_OUT 覆盖。 */
#ifdef TRV_PROFILE
#define TRV_PC_MAX (1u << 18)
static uint64_t trv_op_cnt[256];
static uint64_t trv_pc_hist[TRV_PC_MAX];
static uint64_t trv_pair_sw_lw;
static uint64_t trv_add_total, trv_add_fit64;
static uint64_t trv_sub_total, trv_sub_fit64, trv_sub_under;
static uint64_t trv_addi_total, trv_addi_fit64;
static uint64_t trv_mul_total, trv_mul_fit32;
static uint64_t trv_divu_total, trv_divu_fit64;
static uint64_t trv_remu_total, trv_remu_fit64;
static unsigned trv_prof_on = 1, trv_prof_mask = 15;
static uint64_t trv_last_store_addr, trv_last_store_step;
static int trv_last_store_valid;

static inline void trv_prof_tick(VM *v, Inst *in)
{
    long si;
    if (!trv_prof_on || (v->steps & trv_prof_mask) != 0)
        return;
    trv_op_cnt[in->op]++;
    if ((v->steps & 4095) == 0) {
        si = (long)(in - v->prog);
        if (si >= 0 && si < (long)TRV_PC_MAX)
            trv_pc_hist[si]++;
    }
}

static void trv_prof_dump(long total_steps)
{
    const char *path = getenv("TRV_PROFILE_OUT");
    FILE *f;
    int i;
    if (!path || !*path)
        path = "tmp/trivm_profile.tsv";
    f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "[profile] 无法写 %s\n", path);
        return;
    }
    fprintf(f, "# trivm profile v1\n");
    fprintf(f, "steps %ld\n", total_steps);
    fprintf(f, "sample_mask %u\n", trv_prof_mask);
    for (i = 0; i < 256; i++)
        if (trv_op_cnt[i])
            fprintf(f, "op %d %llu\n", i, (unsigned long long)trv_op_cnt[i]);
    for (i = 0; i < (int)TRV_PC_MAX; i++)
        if (trv_pc_hist[i])
            fprintf(f, "pc %d %llu\n", i, (unsigned long long)trv_pc_hist[i]);
    fprintf(f, "pair_sw_lw %llu\n", (unsigned long long)trv_pair_sw_lw);
    fprintf(f, "add_total %llu\n", (unsigned long long)trv_add_total);
    fprintf(f, "add_fit64 %llu\n", (unsigned long long)trv_add_fit64);
    fprintf(f, "sub_total %llu\n", (unsigned long long)trv_sub_total);
    fprintf(f, "sub_fit64 %llu\n", (unsigned long long)trv_sub_fit64);
    fprintf(f, "sub_under %llu\n", (unsigned long long)trv_sub_under);
    fprintf(f, "addi_total %llu\n", (unsigned long long)trv_addi_total);
    fprintf(f, "addi_fit64 %llu\n", (unsigned long long)trv_addi_fit64);
    fprintf(f, "mul_total %llu\n", (unsigned long long)trv_mul_total);
    fprintf(f, "mul_fit32 %llu\n", (unsigned long long)trv_mul_fit32);
    fprintf(f, "divu_total %llu\n", (unsigned long long)trv_divu_total);
    fprintf(f, "divu_fit64 %llu\n", (unsigned long long)trv_divu_fit64);
    fprintf(f, "remu_total %llu\n", (unsigned long long)trv_remu_total);
    fprintf(f, "remu_fit64 %llu\n", (unsigned long long)trv_remu_fit64);
    fclose(f);
    fprintf(stderr, "[profile] %s\n", path);
}

#define TRI_PROF_TICK(v, in) trv_prof_tick((v), (in))
#define TRI_PROF_ADD(r) do { \
    trv_add_total++; \
    if ((__uint128_t)(r) <= (__uint128_t)UINT64_MAX) trv_add_fit64++; \
} while (0)
#define TRI_PROF_SUB(a, b, r) do { \
    trv_sub_total++; \
    if ((a) < (b)) trv_sub_under++; \
    else if ((__uint128_t)(r) <= (__uint128_t)UINT64_MAX) trv_sub_fit64++; \
} while (0)
#define TRI_PROF_ADDI(r) do { \
    trv_addi_total++; \
    if ((__uint128_t)(r) <= (__uint128_t)UINT64_MAX) trv_addi_fit64++; \
} while (0)
#define TRI_PROF_STORE(addr, step) do { \
    trv_last_store_addr = (uint64_t)(addr); \
    trv_last_store_step = (uint64_t)(step); \
    trv_last_store_valid = 1; \
} while (0)
#define TRI_PROF_LOAD(addr, step) do { \
    if (trv_last_store_valid && (step) == trv_last_store_step + 1 && \
        (uint64_t)(addr) == trv_last_store_addr) \
        trv_pair_sw_lw++; \
} while (0)
#define TRI_PROF_MUL(a, b) do { \
    __uint128_t ua = (a), ub = (b); \
    trv_mul_total++; \
    if (ua <= (__uint128_t)0xffffffffULL && ub <= (__uint128_t)0xffffffffULL) \
        trv_mul_fit32++; \
} while (0)
#define TRI_PROF_DIVREM(a, b, is_div) do { \
    __uint128_t ua = (a), ub = (b); \
    if (is_div) trv_divu_total++; else trv_remu_total++; \
    if (ub != 0 && ua <= (__uint128_t)UINT64_MAX && ub <= (__uint128_t)UINT64_MAX) { \
        if (is_div) trv_divu_fit64++; else trv_remu_fit64++; \
    } \
} while (0)
#else
#define TRI_PROF_TICK(v, in) ((void)0)
#define TRI_PROF_ADD(r) ((void)0)
#define TRI_PROF_SUB(a, b, r) ((void)0)
#define TRI_PROF_ADDI(r) ((void)0)
#define TRI_PROF_STORE(addr, step) ((void)0)
#define TRI_PROF_LOAD(addr, step) ((void)0)
#define TRI_PROF_MUL(a, b) ((void)0)
#define TRI_PROF_DIVREM(a, b, is_div) ((void)0)
#endif

/* 长任务可观测性：TRV_PROGRESS_SEC=N 时每 N 秒向 stderr 打一行
 * steps/pc。用 SIGALRM + SA_RESTART（零热路径开销；不打断 guest 的
 * read/write 系统调用）。默认关闭，不影响既有语义/输出。 */
static VM *volatile g_progress_vm;
static volatile int g_progress_sec;
static void progress_handler(int sig)
{
    VM *v = (VM *)g_progress_vm;
    char buf[96], tmp[24];
    int n = 0, k = 0;
    const char *p;
    unsigned long s;
    unsigned int pc;
    (void)sig;
    if (!v) return;
    p = "\n[progress] steps=";
    while (*p) buf[n++] = *p++;
    s = (unsigned long)v->steps;
    if (!s) tmp[k++] = '0';
    while (s) { tmp[k++] = (char)('0' + s % 10); s /= 10; }
    while (k) buf[n++] = tmp[--k];
    p = " pc=";
    while (*p) buf[n++] = *p++;
    pc = (unsigned int)v->pc_;
    if (!pc) tmp[k++] = '0';
    while (pc) { tmp[k++] = (char)('0' + pc % 10); pc /= 10; }
    while (k) buf[n++] = tmp[--k];
    buf[n++] = '\n';
    write(2, buf, n);
    if (g_progress_sec > 0) alarm((unsigned)g_progress_sec);
}

static int cvm_fetch_slot(VM *v);
static int cvm_align_target(VM *v,__int128_t t);

static inline void vm_out(VM *v, uint8_t c) {
    if(v->out_len>=v->out_cap){v->out_cap=v->out_cap?v->out_cap*2:256;v->output=realloc(v->output,v->out_cap);}
    v->output[v->out_len++]=c;
}

/* tryte 地址向下对齐到 4 的倍数（floor），与 Python `//4*4` 一致。
 * C 整数除法向零截断，负数需修正；地址通常非负，负数仅出现在畸形 JALR 目标。 */
static inline __int128_t align_down4(__int128_t x){
    __int128_t q=x/4;
    if(x%4 && x<0) q--;
    return q*4;
}
/* ---- Zicsr + 特权态辅助（对齐 Python VM 语义）---- */
static inline int csr_valid(__uint128_t a){return a<NCSR && (a==CSR_MSTATUS||a==CSR_MIE||a==CSR_MTVEC||a==CSR_MSCRATCH||a==CSR_MEPC||a==CSR_MCAUSE||a==CSR_MTVAL||a==CSR_MIP);}
static inline void csr_write(VM *v,__uint128_t addr,__uint128_t val){
    if(!csr_valid(addr))return;                       /* 未实现 CSR：写忽略 */
    if(addr==CSR_MTVEC||addr==CSR_MEPC){
        /* 必须先 u() 规整到 [0,MOD_X) 再 s()：CSRRS/CSRRC 的 old|src 可 >= MOD_X，
         * 直接 s(val) 只减一次 MOD_X 会算错 3 补码值（与 Python s(u(val)) 对齐）。 */
        val=u((__uint128_t)s(u(val)));
        /* mepc 4 对齐必须在 3 补码符号域做（align_down4(s(val))）——
         * 直接对 unsigned 规整值截断会算错负地址（CSR fuzz 21 word 实证）。
         * mtvec 保留低 2 tryte 位作向量模式（ADR-24）——原样存、派发时拆。 */
        if(addr==CSR_MEPC) val=u((__uint128_t)align_down4(s(val)));
        /* mtvec 保留低 2 tryte 位作向量模式（ADR-24：0=direct 1=vectored）——
         * 旧实现这里把模式位对齐抹掉，批次 5 起原样存、派发时再拆 */
    }
    v->csr[addr]=umod_M(val);                         /* 无除法取模 */
    if(addr==CSR_MIP && (val&MIP_MTIP)) v->irq_timer=1;  /* 写 mip.MTIP -> 挂起定时器中断 */
}
static void take_trap(VM *v,__uint128_t cause,__uint128_t tval,int from_pc){
    __uint128_t old=v->csr[CSR_MSTATUS],nw=old&~(__uint128_t)MSTATUS_MIE;
    if(old&MSTATUS_MIE)nw|=MSTATUS_MPIE;
    nw&=~((__uint128_t)0x3<<MSTATUS_MPP_SH);
    nw|=(__uint128_t)(v->priv&0x3)<<MSTATUS_MPP_SH;
    v->csr[CSR_MSTATUS]=umod_M(nw);
    csr_write(v,CSR_MEPC,(__uint128_t)from_pc);
    csr_write(v,CSR_MCAUSE,cause);
    csr_write(v,CSR_MTVAL,tval);
    v->priv=3;
    long raw=(long)s(v->csr[CSR_MTVEC]);
    long tgt=(raw/4)*4;                    /* 基址（低 2 tryte 位=模式位，ADR-24） */
    if((raw&1)&&(((cause>>63)&1))){        /* 向量模式且为中断：按 cause 低位散转 */
        long low=(long)(cause&~((__uint128_t)1<<63));
        tgt=tgt+4*low;                     /* MTIMER→base+28、MSI→base+12（4 tryte/槽） */
    }
    if(v->packed){ v->pc_=cvm_align_target(v,tgt); if(v->pc_<0)v->halted=1; }
    else if(tgt>=0&&tgt%4==0&&tgt/4<v->nprog)v->pc_=(int)tgt; else v->halted=1;  /* tryte 地址 */
}
static void mret(VM *v){
    __uint128_t ms=v->csr[CSR_MSTATUS];
    v->priv=(int)((ms>>MSTATUS_MPP_SH)&0x3);
    __uint128_t nw=ms&~((__uint128_t)0x3<<MSTATUS_MPP_SH);
    if(ms&MSTATUS_MPIE)nw|=MSTATUS_MIE; else nw&=~(__uint128_t)MSTATUS_MIE;
    nw|=MSTATUS_MPIE;
    v->csr[CSR_MSTATUS]=umod_M(nw);
    long tgt=(long)s(v->csr[CSR_MEPC]);
    if(v->packed){ v->pc_=cvm_align_target(v,tgt); if(v->pc_<0)v->halted=1; }
    else if(tgt>=0&&tgt%4==0&&tgt/4<v->nprog)v->pc_=(int)tgt; else v->halted=1;  /* tryte 地址 */
}
static inline void csr_op(VM *v,Op op,int rd,int rs1,__uint128_t csr_addr,int oldpc){
    if(op>=OP_CSRRW_H&&op<=OP_CSRRCI_H){          /* 高区归一化（ADR-06） */
        static const Op hmap[6]={OP_CSRRW,OP_CSRRS,OP_CSRRC,OP_CSRRWI,OP_CSRRSI,OP_CSRRCI};
        csr_addr+=2187; op=hmap[op-OP_CSRRW_H];
    }
    if(!csr_topology_ok(csr_addr)){               /* ADR-64：原始域外/ECC 拓扑冗余区 */
        take_trap(v,CAUSE_ILLEGAL,0,oldpc);
        return;
    }
    /* misa（D-06）：只读固定值；所有 CSR 指令均只返回旧值，写忽略 */
    if(csr_addr==CSR_MISA){ v->reg[rd]=umod_M(CVM_MISA_VALUE); return; }
    /* mhartid（ADR-23②）：本核号，只读——早于 NCSR 检查（0xF14=3860 超数组界），
     * 读旧值=核号、写路径整体跳过（高区归一化后直达同一入口） */
    if(csr_addr==0xF14){ v->reg[rd]=umod_M((__uint128_t)v->core_id); return; }
    /* D-05：mcycle/minstret 可写标准计数器（值为 steps+写入偏移）；time 只读 */
    if(csr_addr==CSR_MCYCLE||csr_addr==CSR_MINSTRET){
        __uint128_t *off=csr_addr==CSR_MCYCLE?&v->mcycle_off:&v->minstret_off;
        __uint128_t st=umod_M((__uint128_t)v->steps);
        __uint128_t old=umod_M(*off+st),src2;
        switch(op){
            case OP_CSRRWI:case OP_CSRRSI:case OP_CSRRCI: src2=(__uint128_t)rs1; break;
            default: src2=(rs1<NREG)?v->reg[rs1]:0; break;
        }
        __uint128_t nw;
        if(op==OP_CSRRW||op==OP_CSRRWI) nw=src2;
        else if(op==OP_CSRRS||op==OP_CSRRSI) nw=old|src2;
        else nw=old&~src2;
        nw=umod_M(nw);
        __uint128_t noff=(nw>=st)?(nw-st):(nw+MOD_X-st);
        if(noff>=MOD_X) noff-=MOD_X;
        *off=noff; v->reg[rd]=old; return;
    }
    if(csr_addr==CSR_TIME){
        v->reg[rd]=umod_M((__uint128_t)v->steps); return;
    }
    if(csr_addr==CSR_CYCLE){
        v->reg[rd]=umod_M(v->mcycle_off+umod_M((__uint128_t)v->steps)); return;
    }
    if(csr_addr==CSR_INSTRET){
        v->reg[rd]=umod_M(v->minstret_off+umod_M((__uint128_t)v->steps)); return;
    }
    /* mtime（D-05 私有过渡区 0x1000）：指令步进钟，只读（steps 在指令提交后自增） */
    if(csr_addr==CSR_MTIME){ v->reg[rd]=umod_M((__uint128_t)v->steps); return; }
    /* mtimecmp（D-05 私有过渡区 0x1001）：deadline 存 VM 字段，全操作语义 */
    if(csr_addr==CSR_MTIMECMP){
        __uint128_t old=umod_M(v->mtimecmp),src2;
        switch(op){
            case OP_CSRRWI:case OP_CSRRSI:case OP_CSRRCI: src2=(__uint128_t)rs1; break;
            default: src2=(rs1<NREG)?v->reg[rs1]:0; break;
        }
        __uint128_t nw;
        if(op==OP_CSRRW||op==OP_CSRRWI) nw=src2;
        else if(op==OP_CSRRS||op==OP_CSRRSI) nw=old|src2;
        else nw=old&~src2;
        v->mtimecmp=nw; v->reg[rd]=old; return;
    }
    /* csr_addr 来自 7-trit 字段(0..2186)，可能超出 csr[NCSR=900] 范围：
     * 越界按未实现 CSR 处理——读 0、写忽略，与 Python VM 的 dict.get 行为一致，
     * 杜绝数组越界读/写。 */
    if(csr_addr>=NCSR){ v->reg[rd]=0; return; }
    __uint128_t old=umod_M(v->csr[csr_addr]);
    __uint128_t src;
    switch(op){
        case OP_CSRRWI:case OP_CSRRSI:case OP_CSRRCI: src=(__uint128_t)rs1; break;  /* 立即数版：rs1 字段是 uimm */
        default: src=(rs1<NREG)?v->reg[rs1]:0; break;                                 /* 寄存器版 */
    }
    if(op==OP_CSRRW||op==OP_CSRRWI)csr_write(v,csr_addr,src);
    else if(op==OP_CSRRS||op==OP_CSRRSI)csr_write(v,csr_addr,old|src);
    else if(op==OP_CSRRC||op==OP_CSRRCI)csr_write(v,csr_addr,old&~src);
    v->reg[rd]=old;   /* 已 umod_M，无需再取模 */
}
/* 无除法器 divmod243 前置声明（定义在 trit 表之后，供 load/store 复用） */
static inline uint64_t divmod243(__uint128_t x, uint8_t *rem);
/* store_word/load_word 本轮去除法化：
 * 原实现对每个 tryte 用 val/POW3[5*i]%243（POW3 是变量除数 → __udivmodti4），
 * 且末尾 val%MOD_X 又是一次 128 位取模。改为：
 *   - store：反复 divmod243（magic mul+shift，零除法）取 8 个 tryte；
 *   - load ：正向乘 243 累加（p*=243 为常数乘），且 8×(<243)×243^i < 3^40=MOD_X，
 *            天然落在值域内，省去 val%MOD_X。
 * 二者彻底消除 SW/LW 中的软件 128 位除法调用。 */
/* 无锁内部版：调用者已在共享锁内（AMO/LR/SC）或确定单线程。 */
static inline void store_word_nl(VM *v, __int128_t addr, __uint128_t val){
    __uint128_t q = val < MOD_X ? val : umod_M(val);  /* 防御分支也零除法 */
    for(int i=0;i<WORD_TRYTES;i++){             /* 当前目标 word = 8 tryte */
        uint8_t t; q = divmod243(q, &t);
        __int128_t a=addr+i; if(a>=0&&a<MEMSZ) v->mem_ref[a]=t;
    }
}
/* ---- 40 trit word 装入 ----
 * 45 时代存档（2 组×4 tryte 与 3 组×3 tryte 打包两条路线的实测对比：
 * G3=3^15 打包实测 LW 8.67 ns → 2.95 ns；store 方向因 __uint128 % 无法强度削减
 * 退化为 __umodti4，实测慢 4×，故 store 维持逐 tryte divmod243）。
 * ADR-01 v2 现实现：2 组 × 4 tryte（3^20 < 2^64），见 load_word_nl。 */
#define G3 (14348907ULL)            /* 243^3 = 3^15 < 2^24 */
#ifdef TRIRV_LOADFAST
/* 写路径已保证 0..242；读路径的洞字节 243..255 归一化可直接减 243。 */
static inline uint8_t norm_tryte(uint8_t b){ return b < 243 ? b : (uint8_t)(b - 243); }
#else
static inline uint8_t norm_tryte(uint8_t b){ return (uint8_t)(b % 243); }
#endif
#ifdef TRV_AUDIT_CANONICAL
/* ADR-40 审计：首次读到 243..255 时记录 PC/地址/值并确定性停机。
 * noinline + used 防止优化器把审计调用整段删除（TDD 构建自检）。 */
static volatile int g_audit_canonical;
static __attribute__((noinline, used)) void audit_fail(VM *v, uint8_t b, __int128_t addr){
    fprintf(stderr, "[audit] noncanonical tryte=%u addr=%lld pc=%d\n",
            (unsigned)b, (long long)addr, v->pc_);
    v->halted = 1;
    v->exit_code = 125;
}
static inline uint8_t audit_tryte(VM *v, uint8_t b, __int128_t addr){
    if (__builtin_expect(g_audit_canonical && b > 242, 0)) {
        audit_fail(v, b, addr);
        return 0;
    }
    return norm_tryte(b);
}
#else
#define audit_tryte(v,b,addr) norm_tryte(b)
#endif
static inline __uint128_t load_word_nl(VM *v, __int128_t addr){
    /* ADR-01 v2：word = 8 tryte（base-243），2×4-tryte 组加权求和。
     * 关键：tryte 权重是 243^i（tryte = 5 trit），不是 3^i（trit 权重）——
     * 3^i 版会让凡含 tryte ≥3 的字全错（只对第 1 个 tryte）。
     * 每组 4 tryte < 243^4 = 3^20 < 2^35，uint64/u128 内安全。 */
    static const __uint128_t P243[5]={1,243,59049,14348907,3486784401};
    __uint128_t g0=0,g1=0;
    for(int i=0;i<4;i++){
        __int128_t a=addr+i;
        uint8_t t=(a>=0&&a<MEMSZ)?audit_tryte(v,v->mem_ref[a],a):0;
        g0+=(__uint128_t)t*P243[i];
    }
    for(int i=0;i<4;i++){
        __int128_t a=addr+4+i;
        uint8_t t=(a>=0&&a<MEMSZ)?audit_tryte(v,v->mem_ref[a],a):0;
        g1+=(__uint128_t)t*P243[i];
    }
    return g0 + g1*P243[4];
}
/* S2/B1 T4 写 watchpoint（TRV_WATCH=a,b,c  TRV_WATCH_FROM/TO=步窗）：
   抓 BSS 污染写点——free 自环 cur=32 的写入者。只读诊断，默认关闭零开销。 */
static long trv_watch_addrs[8]; static int trv_watch_n = -1;
static long trv_watch_from, trv_watch_to;
static void trv_watch_init(void){
    const char *e = getenv("TRV_WATCH");
    trv_watch_n = 0;
    if (e && *e) { const char *p = e; while (*p && trv_watch_n < 8) {
        trv_watch_addrs[trv_watch_n++] = strtol(p, (char **)&p, 0); if (*p == ',') p++; } }
    const char *f = getenv("TRV_WATCH_FROM"), *t = getenv("TRV_WATCH_TO");
    trv_watch_from = f ? atol(f) : 0; trv_watch_to = t ? atol(t) : 1L<<60;
}
static inline void trv_watch_hit(VM *v, __int128_t addr, __uint128_t val){
    if (trv_watch_n <= 0 || v->steps < trv_watch_from || v->steps > trv_watch_to) return;
    long a = (long)addr;
    for (int i = 0; i < trv_watch_n; i++)
        if (a <= trv_watch_addrs[i] && trv_watch_addrs[i] < a + WORD_TRYTES)
            fprintf(stderr, "[WATCH] step=%ld pc=%d addr=%ld target=%ld val=%lld ra=%lld\n",
                    v->steps, v->pc_, a, trv_watch_addrs[i], (long long)val, (long long)v->reg[1]);
}
static inline void store_word(VM *v, __int128_t addr, __uint128_t val){
    if(addr==CVM_ACLINT_MTIME_BASE) return;          /* D-05: platform MTIME read-only */
    if(addr==CVM_ACLINT_MTIMECMP_BASE){ v->mtimecmp=umod_M(val); return; }
    trv_watch_hit(v, addr, val);
    if(v->shared) sh_lock(v->sync);
    store_word_nl(v,addr,val);
    if(v->shared){ __atomic_fetch_add(&v->sync->version,1,__ATOMIC_RELAXED); sh_unlock(v->sync); }
}
static inline __uint128_t load_word(VM *v, __int128_t addr){
    if(addr==CVM_ACLINT_MTIME_BASE) return umod_M((__uint128_t)v->steps);
    if(addr==CVM_ACLINT_MTIMECMP_BASE) return umod_M(v->mtimecmp);
    if(v->shared) sh_lock(v->sync);
    __uint128_t val=load_word_nl(v,addr);
    if(v->shared) sh_unlock(v->sync);
    return val;
}
/* store_tryte 取低 tryte：用 divmod243 取余（magic 无除法）。 */
static inline void store_tryte(VM *v, __int128_t addr, __uint128_t val){
    if(addr>=0&&addr<MEMSZ){uint8_t r;divmod243(val,&r);v->mem_ref[addr]=r;}
}
static inline uint8_t load_tryte(VM *v, __int128_t addr){return (addr>=0&&addr<MEMSZ)?audit_tryte(v,v->mem_ref[addr],addr):0;}

/* 三进制 trit 表 + tryte 级 min/max/not/xor 查表（逐元素优化核心） */
static uint8_t TRIT_TAB[243][5];
static uint8_t LUT_MIN[243][243], LUT_MAX[243][243], LUT_XOR[243][243], LUT_NOT[243];
static uint8_t LUT_LIT1[243], LUT_LIT2[243];   /* Post literal x^1/x^2（§6.1） */
static void init_trit_tab(void){
    for(int v=0;v<243;v++){int x=v;for(int i=0;i<5;i++){TRIT_TAB[v][i]=x%3;x/=3;}}
    for(int a=0;a<243;a++){
        int x=a;uint8_t nt=0,l1=0,l2=0,p=1;
        for(int i=0;i<5;i++){int t=x%3;nt+=(2-t)*p;l1+=((t+1)%3)*p;l2+=((t+2)%3)*p;x/=3;p*=3;}
        LUT_NOT[a]=nt;LUT_LIT1[a]=l1;LUT_LIT2[a]=l2;
        for(int b=0;b<243;b++){
            x=a;int y=b;uint8_t mn=0,mx=0,xr=0;p=1;
            for(int i=0;i<5;i++){int ta=x%3,tb=y%3;x/=3;y/=3;
                mn+=(ta<tb?ta:tb)*p;mx+=(ta>tb?ta:tb)*p;
                xr+=((ta+tb)%3)*p;p*=3;}
            LUT_MIN[a][b]=mn;LUT_MAX[a][b]=mx;LUT_XOR[a][b]=xr;
        }
    }
}
/* 无除法器 divmod 243：用 magic 乘法 + 位移 + 无分支修正替代硬件 div。
 * 恒等式 2^64 = 75912527052302681*243 + 133；MULT=ceil(2^64/243) 的 mulhi 商误差至多+1。
 * word < 3^40 < 2^64（此时 hi=0 走快路径；拆解式对任意 uint128 仍通用）。
 * 全程零 div 指令。 */
#define DV_MAGIC 75912527052302682ULL   /* floor(2^64/243)+1 */
#define DV_Q64   75912527052302681ULL   /* 2^64 // 243 */
#define DV_R64   133                    /* 2^64 % 243 */
static inline uint64_t div243(uint64_t y){
    uint64_t q=(uint64_t)(((__uint128_t)y*DV_MAGIC)>>64);
    q -= (q*243>y);                     /* 偏大则减1（sbb，无分支） */
    return q;
}
static inline uint64_t divmod243(__uint128_t x,uint8_t *rem){
    uint64_t hi=(uint64_t)(x>>64),lo=(uint64_t)x;
    __uint128_t mid=(__uint128_t)hi*DV_R64+lo;
    uint64_t m_hi=(uint64_t)(mid>>64),m_lo=(uint64_t)mid;
    uint64_t qmid=m_hi?DV_Q64+div243(m_lo+DV_R64):div243(m_lo);
    uint64_t q=hi*DV_Q64+qmid;
    *rem=(uint8_t)(x-(__uint128_t)q*243);
    return q;
}
/* 无除法器三进制右移：v / 3^sh（sh = 移位量 % 3^7 ∈ [0,2186]）。
 * 每 5 个 trit 对应一次 divmod243（除以 243=3^5，magic 无除法），余下 <5 trit 用
 * 逐 trit 除以 3（常数 3 的除法由编译器优化为乘法逆元）。全程零 128 位硬件除法。
 * 正确性：v < 3^40，除 3^sh 商必 < 3^40，天然落在值域内。 */
static inline __uint128_t shr3(__uint128_t v, long sh){
    uint8_t t;
    while(sh>=5){ v=divmod243(v,&t); sh-=5; }         /* 每步 ÷3^5 */
    while(sh-->0){ v=v/3; }                            /* 余 0..4 步 ÷3（常量除数） */
    return v;
}
/* 三进制算术右移：有符号值 ÷3^sh，向零取整（对齐 divmod_word / Python SRA）。
 * sh>=40 时商为 0；否则用无除法器 divmod_word 取商后按 3 补码存回。 */
static inline __uint128_t sar3(__uint128_t word, long sh){
    if(sh<=0) return word;
    if(sh>=XLEN) return 0;
    __int128_t q;
    divmod_word(s(word), (__int128_t)POW3[sh], &q, NULL);
    return u(q);
}
/* 三进制左移：word * 3^sh mod 3^40。sh>=40 时结果为 0，sh<=0 时不变。
 * 恒等式 (word·3^sh) mod 3^40 = (word mod 3^(40-sh))·3^sh 保证两个因子乘积 < 3^40，
 * 规避原 for 循环在 sh 可达 2186 时的 __uint128 溢出。 */
static inline __uint128_t shl3(__uint128_t word, long sh){
    if(sh<=0) return word;
    if(sh>=XLEN) return 0;
    return (word % POW3[XLEN-sh]) * POW3[sh];
}
/* TSEXT：取 word 低 5 trit（1 tryte）按 3 补码符号扩展到 40-trit 字。 */
static inline __uint128_t tsext(__uint128_t word){
    return u(sx(word % 243, 5));                       /* 243=3^5 */
}
/* LH 的符号扩展：取 word 低 10 trit（2 tryte）按 3 补码扩展到 40 trit。
 * 半阈值 (3^10-1)//2 = 29524；RISC-V 的 LH 就是符号扩展，本 ISA 与之对齐。 */
static inline __uint128_t sx10(__uint128_t word){
    return u(sx(word % 59049, 10));                    /* 59049=3^10 */
}
/* LW4 的符号扩展：取 word 低 20 trit（4 tryte，__tint2 档）按 3 补码扩展到 40 trit。
 * 半阈值 (3^20-1)//2 = 1743392200；与 LB/LH 同款半阈值口径。 */
static inline __uint128_t sx20(__uint128_t word){
    return u(sx(word % 3486784401ULL, 20));            /* 3486784401=3^20 */
}
/* 优化版三值运算：无除法器取 tryte + 查表 + 正向累加。
 * 相比 45 时代的 unpack(9×128位除法)+SIMD-min+pack(45×乘加)：tryte 提取改为
 * 8 次 magic mul+shift（零除指令），运算由 40 次逐 trit 降为 8 次查表。
 * mode 0=min 1=max 2=not 3=(a+b) mod 3 4=lit1 5=lit2（Post literal，§6.1） */
static __uint128_t tritwise(int mode,__uint128_t a,__uint128_t b){
    __uint128_t res=0,p=1;
    for(int i=0;i<WORD_TRYTES;i++){
        uint8_t ta,tb;
        a=divmod243(a,&ta); b=divmod243(b,&tb);
        uint8_t r=(mode==0)?LUT_MIN[ta][tb]:(mode==1)?LUT_MAX[ta][tb]:
                    (mode==2)?LUT_NOT[ta]:(mode==3)?LUT_XOR[ta][tb]:
                    (mode==4)?LUT_LIT1[ta]:LUT_LIT2[ta];
        res+=(__uint128_t)r*p;p*=243;
    }
    return res;
}

/* 无除法器 80-trit 乘法：x,y < 3^40，全积 < 3^80。
 * tryte schoolbook：把两数各拆 8 个 tryte(base 243)，卷积得至多 15 tryte，
 * 进位传播后低 8 tryte=lo(积 mod 3^40)、高 8 tryte=hi(积 / 3^40)。
 * 全程只有 divmod243(magic) 与 32 位乘加，零 128 位硬件除法。
 * 用于 MULH/MULHSU/MULHU 取高半，根治原 u(a*b) 在 __int128 上的溢出。 */
static inline void mul80(__uint128_t x,__uint128_t y,
                         __uint128_t *lo,__uint128_t *hi){
    uint8_t xd[WORD_TRYTES],yd[WORD_TRYTES];
    for(int i=0;i<WORD_TRYTES;i++){ x=divmod243(x,&xd[i]); y=divmod243(y,&yd[i]); }
    uint32_t acc[2*WORD_TRYTES]={0};
    for(int i=0;i<WORD_TRYTES;i++)
        for(int j=0;j<WORD_TRYTES;j++) acc[i+j]+=(uint32_t)xd[i]*(uint32_t)yd[j]; /* <8*243^2<2^20 */
    uint32_t carry=0;
    for(int k=0;k<2*WORD_TRYTES;k++){ uint32_t w=acc[k]+carry; acc[k]=w%243; carry=w/243; }
    __uint128_t l=0,h=0,p=1;
    for(int i=0;i<WORD_TRYTES;i++){ l+=(__uint128_t)acc[i]*p; p*=243; }          /* p: 1..3^40 */
    p=1;
    for(int i=0;i<WORD_TRYTES;i++){ h+=(__uint128_t)acc[WORD_TRYTES+i]*p; p*=243; }
    *lo=l; *hi=h;
}
/* 三进制乘法低半：MUL 只需 (x*y) mod 3^40，低 8 个 tryte 的卷积与进位即可，
 * 省去高 8 tryte 的 28 次乘加 + 进位传播（相比 mul80 减约 44% 乘加）。 */
static const __uint128_t MOD40 = (((__uint128_t)0) << 64) + 12157665459056928801ULL;  /* 3^40 = 12157665459056928801 */

/* M6→ADR-01 v2（40-trit）：a,b < 3^40 < 2^64 → 积 < 2^128，u128 内一次乘一次模即可
 *（45 时代的 c128 分解撤销——3^40 恰好装进 uint64 是本次字长修订的核心红利）。 */
static inline __uint128_t mulmod40_fast(__uint128_t a,__uint128_t b){
#ifdef TRIRV_ARITHFAST
    /* 双侧 <3^20 时乘积 <3^40 免取模（阈值 3^20-1=3486784400；
     * 2^32 档在 3^40 下不闭合：积可落在 [3^40,2^64) 逃过取模） */
    if (__builtin_expect(a <= (__uint128_t)3486784400ULL &&
                         b <= (__uint128_t)3486784400ULL, 1))
        return (__uint128_t)((uint64_t)a * (uint64_t)b);
#endif
    return (a * b) % MOD40;
}
/* 三进制乘法低半：MUL 的卷积 oracle（mul80_lo），主路径已由 mulmod40_fast
 * （u128 一次乘模）取代。历史读数：45 时代 HANDOFF-mul45-mod-fast.md 实测
 * 67→15.2 ns/op，200000 随机向量逐位互验。 */
static inline __uint128_t mul80_lo(__uint128_t x,__uint128_t y){
#ifdef TRIRV_ARITHFAST
    /* 双侧 <3^20 时乘积 <3^40，直接是规范 40-trit 值（3^20-1=3486784400）。 */
    if (__builtin_expect(x <= (__uint128_t)3486784400ULL &&
                         y <= (__uint128_t)3486784400ULL, 1))
        return (__uint128_t)((uint64_t)x * (uint64_t)y);
#endif
    uint8_t xd[WORD_TRYTES],yd[WORD_TRYTES];
    for(int i=0;i<WORD_TRYTES;i++){ x=divmod243(x,&xd[i]); y=divmod243(y,&yd[i]); }
    uint32_t acc[WORD_TRYTES]={0};
    for(int i=0;i<WORD_TRYTES;i++)
        for(int j=0;i+j<WORD_TRYTES;j++) acc[i+j]+=(uint32_t)xd[i]*(uint32_t)yd[j];
    uint32_t carry=0;
    for(int k=0;k<WORD_TRYTES;k++){ uint32_t w=acc[k]+carry; acc[k]=w%243; carry=w/243; }
    __uint128_t l=0,p=1;
    for(int i=0;i<WORD_TRYTES;i++){ l+=(__uint128_t)acc[i]*p; p*=243; }
    return l;  /* 高 tryte 进位自然丢弃 = mod 3^40 */
}

/* MULH 系列统一实现：按 opcode 决定操作数的有/无符号解释，返回高半(3 补码 word)。 */
static inline __uint128_t mulh_hi(Op op,__uint128_t av,__uint128_t bv){
    __uint128_t lo,hi,xa=av,xb=bv;
    if(op!=OP_MULHU && s(av)<0) xa=MOD_X-av;   /* 有符号 a 取幅值 */
    if(op==OP_MULH  && s(bv)<0) xb=MOD_X-bv;   /* 有×有时 b 也取幅值 */
    mul80(xa,xb,&lo,&hi);
    int neg=(op==OP_MULH)?((s(av)<0)^(s(bv)<0)):(op==OP_MULHSU)?(s(av)<0):0;
    /* floor(prod/3^40)：负积且低位非零时，幅值高半需进位后再取补码，
     * 与 Python prod//MOD 的 floor 语义一致（原实现向零截断，负数差 1）。 */
    if(!neg) return hi;
    __uint128_t r=hi+((neg&&lo)?1:0);
    return r?(MOD_X-r):0;
}

/* A 扩展原子读改写。共享模式下全程持锁 -> 对公共内存原子；单线程直接执行。
 * 语义对齐 Python VM：LR 建保留；SC 校验保留+version 后写回并返回 0/1；
 * AMO 读改写返回旧值。addr = 有符号 reg[rs1]。 */
static inline void amo_exec(VM *v,Op op,int rd,int rs1,int rs2){
    __int128_t addr=s(v->reg[rs1]);
    if(v->shared) sh_lock(v->sync);
    if(op==OP_LRW){
        v->reg[rd]=load_word_nl(v,addr);
        v->lr_addr=addr; v->lr_valid=1;
        v->lr_version=v->sync?__atomic_load_n(&v->sync->version,__ATOMIC_RELAXED):0;
    } else if(op==OP_SCw){
        uint64_t cur=v->sync?__atomic_load_n(&v->sync->version,__ATOMIC_RELAXED):0;
        if(v->lr_valid && v->lr_addr==addr && cur==v->lr_version){
            store_word_nl(v,addr,v->reg[rs2]);
            if(v->sync)__atomic_fetch_add(&v->sync->version,1,__ATOMIC_RELAXED);
            v->reg[rd]=0;
        } else v->reg[rd]=1;
        v->lr_valid=0;
    } else {
        __uint128_t old=load_word_nl(v,addr),src=v->reg[rs2],newv;
        switch(op){
            case OP_AMOADD:  newv=u(s(old)+s(src)); break;
            case OP_AMOSWAP: newv=src; break;
            /* 原子位运算同样按逐 trit 三值逻辑（与 AND/OR/XOR 一致） */
            case OP_AMOAND:  newv=tritwise(0,old,src); break;
            case OP_AMOOR:   newv=tritwise(1,old,src); break;
            case OP_AMOXOR:  newv=tritwise(3,old,src); break;
            case OP_AMOMIN:  newv=u(s(old)<s(src)?s(old):s(src)); break;
            case OP_AMOMAX:  newv=u(s(old)>s(src)?s(old):s(src)); break;
            case OP_AMOMINU: newv=(old<src?old:src); break;
            case OP_AMOMAXU: newv=(old>src?old:src); break;
            default:         newv=old; break;
        }
        store_word_nl(v,addr,newv);
        if(v->sync)__atomic_fetch_add(&v->sync->version,1,__ATOMIC_RELAXED);
        v->reg[rd]=old;
        v->lr_valid=0;                 /* AMO 破坏保留 */
    }
    if(v->shared) sh_unlock(v->sync);
}
/* 普通 store 破坏本核 LR 保留（区间重叠判断，与 Python _overlap 对齐）。 */
static inline void snoop_store(VM *v,__int128_t addr,int size){
    if(v->lr_valid && v->lr_addr>=0 && addr<v->lr_addr+XLEN/5 && v->lr_addr<addr+size)
        v->lr_valid=0;
}

/* ---------------- syscall ---------------- */
enum{SYS_GETCWD=17,SYS_OPENAT=56,SYS_CLOSE=57,SYS_LSEEK=62,SYS_READ=63,SYS_WRITE=64,
SYS_READV=65,SYS_WRITEV=66,SYS_FSTATAT=79,SYS_FSTAT=80,SYS_EXIT=93,SYS_EXIT_GROUP=94,
SYS_SET_TID=96,SYS_FUTEX=98,SYS_CLOCK=113,SYS_YIELD=124,SYS_SIGACTION=134,
SYS_SIGPROCMASK=135,SYS_SIGRETURN=139,SYS_UNAME=160,SYS_GETPID=172,SYS_GETTID=178,
SYS_MUNMAP=215,SYS_MMAP=222,SYS_MPROTECT=226,SYS_BRK=214,SYS_GETRANDOM=278,
SYS_UNLINK=87,SYS_RENAME=82,SYS_UNLINKAT=35,SYS_RENAMEAT=38,
/* ---- TriRV 扩展区（Linux 编号空间之外的自定义原语）----
 * read8/write8：8-bit 视图层。octet(0..255) <-> 双 tryte [lo=o%243, hi=o/243]，
 * 内存保持纯三进制（tryte 仍 0..242），musl 的 CHAR_BIT==8 依赖由边界编解码满足。 */
SYS_READ8=5000,SYS_WRITE8=5001,
SYS_TRI_SETJMP=5100,SYS_TRI_LONGJMP=5101,
/* ---- T11 AMP：mailbox + coreid（多实例协作，与 PyVM 逐常量一致）---- */
SYS_COREID=5010,SYS_MSEND=5011,SYS_MRECV=5012,
/* ADR-23①：阻塞收 + 核间中断 */
SYS_MRECVW=5013,SYS_MIPI=5014};
#define E_BADF  (-9)
#define E_INVAL (-22)
#define E_NOMEM (-12)
#define E_NOSYS (-38)

/* 返回 1=mrecvw 挂起（调用方跳过 a0 写回；pc 已回卷） */
/* ---- 6.3b 虚拟磁盘（ADR-39/6.1 拍板：宿主沙箱目录透传）----
 * 沙箱口径：VM 进程 CWD 为根；路径拒绝绝对形态与 ".." 穿越。
 * guest fd 与宿主 fd 同值直通（宿主 open 天然 ≥3；0/1/2 归 stdin/out/err）。
 * 旗标口径：guest 用 Linux 数值（preprocess 折算），宿主翻译（macOS 的
 * O_CREAT/O_EXCL/O_TRUNC/O_APPEND 数值不同——按位重组而非直通）。 */
static int vdisk_path(VM *v,__int128_t addr,char*out,int cap){
    int n=0;
    /* binary_c guest 的路径串是 _BinChar（每字符 [lo,hi] 双 tryte）。 */
    int p8=getenv("TRV_PATH8")!=0;
    while(1){
        if(addr<0||addr>=MEMSZ||n>=cap-1) return 0;
        uint8_t t=v->mem_ref[addr]%243;
        if(t==0) break;
        if(p8){
            uint8_t hi=v->mem_ref[addr+1]%243;
            t=(uint8_t)(t+243*hi);
            addr+=2;
        } else addr++;
        out[n++]=(char)t;
    }
    out[n]=0;
    if(n==0||out[0]=='/') return 0;              /* 空/绝对路径拒绝 */
    {   char*p=out;                              /* ".." 组件拒绝（沙箱穿越） */
        while(*p){ if(p[0]=='.'&&p[1]=='.'&&(p[2]=='/'||p[2]==0)) return 0; p++; }
    }
    return 1;
}
static int host_open_flags(int g){
    int h=g&3;                                   /* O_ACCMODE 两宿同值 */
    if(g&64)h|=O_CREAT; if(g&128)h|=O_EXCL; if(g&512)h|=O_TRUNC;
    if(g&1024)h|=O_APPEND; if(g&2048)h|=O_NONBLOCK;
    return h;
}
static int syscall_vm(VM *v,__int128_t oldpc){
    __int128_t num=s(v->reg[17]);
    __int128_t a0=s(v->reg[10]),a1=s(v->reg[11]),a2=s(v->reg[12]),a3=s(v->reg[13]);
    int canon=0;
    if((num>=6000&&num<7000)||(num>=11000&&num<11002)){
        num-=6000; canon=1;   /* binary-canonical return（含 read8/write8） */
    }
    if(num==0){v->halted=1;return 0;}
    __int128_t ret=0;
    if(num==SYS_WRITE){
        if(a2<0) ret=E_INVAL;                       /* 畸形 count：与 Python VM 统一 */
        else if(a0>=3&&a1>=0&&a1<MEMSZ){             /* 6.3b：虚拟磁盘写 */
            ssize_t got=write((int)a0,(void*)(v->mem_ref+a1),(size_t)a2);
            ret=(got<0)?-5:(__int128_t)got;
        }
        else if((a0==1||a0==2)&&a1>=0&&a1<MEMSZ){
            __int128_t n=a2;if(a1+n>MEMSZ)n=MEMSZ-a1;
            for(__int128_t i=0;i<n;i++)vm_out(v,v->mem_ref[a1+i]);ret=n;
        } else ret=E_BADF;
    } else if(num==SYS_READ){
        if(a0>=3&&a1>=0&&a1<MEMSZ){                  /* 6.3b：虚拟磁盘读 */
            if(a2<0) ret=E_INVAL;
            else{
                ssize_t got=read((int)a0,(void*)(v->mem_ref+a1),(size_t)a2);
                ret=(got<0)?-5:(__int128_t)got;
            }
        } else if(a0==0&&a1>=0&&a1<MEMSZ){
            size_t n=(size_t)a2;if(n>v->stdin_len-v->stdin_pos)n=v->stdin_len-v->stdin_pos;
            if((size_t)(a1+n)>MEMSZ)n=MEMSZ-(size_t)a1;
            memcpy(v->mem_ref+a1,v->stdin_data+v->stdin_pos,n);v->stdin_pos+=n;ret=(__int128_t)n;
        } else ret=0;
    } else if(num==SYS_READ8){
        /* a0=fd(0=stdin,>=3 vdisk) a1=tryte缓冲地址 a2=octet数；
           每 octet 编 2 tryte [lo=o%243,hi=o/243]（8-bit 视图唯一无损表示）。 */
        if(a2<0) ret=E_INVAL;
        else if(a0==0&&a1>=0&&a1+2*a2<=MEMSZ){
            size_t want=(size_t)a2, left=v->stdin_len-v->stdin_pos;
            size_t n=want<left?want:left;
            if((size_t)(a1+2*( __int128_t)n)>MEMSZ)n=(size_t)((MEMSZ-a1)/2);
            for(size_t i=0;i<n;i++){
                uint8_t o=v->stdin_data[v->stdin_pos+i];
                v->mem_ref[a1+2*i]=(uint8_t)(o%243);
                v->mem_ref[a1+2*i+1]=(uint8_t)(o/243);
            }
            v->stdin_pos+=n;ret=(__int128_t)n;
        } else if(a0>=3&&a1>=0&&a1+2*a2<=MEMSZ){
            uint8_t tmp[512];
            __int128_t done=0;
            while(done<a2){
                int chunk=(a2-done>512)?512:(int)(a2-done);
                ssize_t got=read((int)a0,tmp,(size_t)chunk);
                if(got<0){ ret=done?done:-5; break; }
                if(got==0){ ret=done; break; }   /* EOF：与 PyVM/stdin 同口径 0 */
                for(ssize_t i=0;i<got;i++){
                    uint8_t o=tmp[i];
                    v->mem_ref[a1+2*(done+i)]=(uint8_t)(o%243);
                    v->mem_ref[a1+2*(done+i)+1]=(uint8_t)(o/243);
                }
                done+=got;
            }
            if(done==a2) ret=a2;
        } else ret=E_BADF;
    } else if(num==SYS_WRITE8){
        /* a0=fd(1=stdout,2=stderr,>=3 vdisk 文件) a1=tryte缓冲地址
         * a2=octet数；每 2 tryte [lo,hi] 解 1 octet。
         * 0.1.20：fd>=3 允许写文件（TRV 容器头部 243..255 的 octet 必须
         * 经此通道落到宿主文件；路径仍来自沙箱 openat，未扩大访问面）。 */
        if(a2<0) ret=E_INVAL;
        else if((a0==1||a0==2)&&a1>=0&&a1+2*a2<=MEMSZ){
            for(__int128_t i=0;i<a2;i++){
                uint32_t lo=v->mem_ref[a1+2*i]%243, hi=v->mem_ref[a1+2*i+1]%243;
                vm_out(v,(uint8_t)(lo+243*hi));      /* hi∈{0,1}：合法视图要求，越界值截断 */
            }
            ret=a2;
        } else if(a0>=3&&a1>=0&&a1+2*a2<=MEMSZ){
            uint8_t tmp[512];
            __int128_t done=0;
            while(done<a2){
                int chunk=(a2-done>512)?512:(int)(a2-done);
                for(int i=0;i<chunk;i++){
                    uint32_t lo=v->mem_ref[a1+2*(done+i)]%243;
                    uint32_t hi=v->mem_ref[a1+2*(done+i)+1]%243;
                    tmp[i]=(uint8_t)(lo+243*hi);
                }
                ssize_t got=write((int)a0,tmp,(size_t)chunk);
                if(got<=0){ ret=done?done:-5; break; }
                done+=got;
            }
            if(done==a2) ret=a2;
        } else ret=E_BADF;
    } else if(num==SYS_COREID){
        ret=v->core_id;                                     /* 单实例（amp=NULL）恒 0 */
    } else if(num==SYS_MSEND){
        /* a0=dst a1=buf a2=len → 0 | -3 无此核/自环 | -105 邮箱满 | -22 畸形 */
        AmpHub*h=v->amp;
        if(!h) ret=-3;
        else if(a0<0||a0>=h->ncores||a0==v->core_id) ret=-3;
        else if(a2<0||a2>AMP_MSG_MAX) ret=E_INVAL;
        else if(h->count[a0]>=AMP_MBOX_SLOTS) ret=-105;
        else if(a1<0||a1+a2>MEMSZ) ret=E_INVAL;             /* buf 越界：不投递 */
        else{
            int slot=(h->head[a0]+h->count[a0])%AMP_MBOX_SLOTS;
            h->src[a0][slot]=v->core_id;
            h->len[a0][slot]=(int)a2;
            for(int i=0;i<a2;i++) h->data[a0][slot][i]=v->mem_ref[a1+i]%243;
            h->count[a0]++;
            if(h->blocked[a0]) h->blocked[a0]=0;   /* 唤醒 mrecvw 挂起核（消息先入队，FIFO 必中） */
            ret=0;
        }
    } else if(num==SYS_MRECV){
        /* a0=src(-1=任意) a1=buf a2=max → n | -2 空 | -22 畸形（FIFO 序取首个匹配） */
        AmpHub*h=v->amp;
        if(!h) ret=-2;
        else if(a2<0) ret=E_INVAL;
        else{
            int me=v->core_id,found=-1;
            for(int k=0;k<h->count[me]&&found<0;k++){
                int slot=(h->head[me]+k)%AMP_MBOX_SLOTS;
                if(a0<0||h->src[me][slot]==a0) found=k;
            }
            if(found<0) ret=-2;
            else{
                int slot=(h->head[me]+found)%AMP_MBOX_SLOTS;
                int n=h->len[me][slot];
                if(a2<n) n=(int)a2;
                if(a1<0||a1+n>MEMSZ){ ret=E_INVAL; }        /* buf 越界：不消费 */
                else{
                    for(int i=0;i<n;i++) v->mem_ref[a1+i]=h->data[me][slot][i];
                    for(int k=found;k<h->count[me]-1;k++){   /* 线性弹出保序 */
                        int c=(h->head[me]+k)%AMP_MBOX_SLOTS;
                        int nx=(h->head[me]+k+1)%AMP_MBOX_SLOTS;
                        h->src[me][c]=h->src[me][nx];
                        h->len[me][c]=h->len[me][nx];
                        memcpy(h->data[me][c],h->data[me][nx],AMP_MSG_MAX);
                    }
                    h->count[me]--;
                    ret=n;
                }
            }
        }
    } else if(num==SYS_MRECVW){
        /* mrecvw(src,buf,max)（ADR-23①）：mrecv 语义 + 空匹配挂起。
         * 挂起 = pc 回卷到本 ECALL（唤醒后重执行即重试）+ hub.blocked 登记，
         * 返回 1 → 调用方不写 a0（硬件阻塞 I/O 口径）。 */
        AmpHub*h=v->amp;
        if(!h) ret=-2;                                       /* 单实例：无唤醒源，即时返回 */
        else if(a2<0) ret=E_INVAL;
        else{
            int me=v->core_id,found=-1;
            for(int k=0;k<h->count[me]&&found<0;k++){
                int slot=(h->head[me]+k)%AMP_MBOX_SLOTS;
                if(a0<0||h->src[me][slot]==a0) found=k;
            }
            if(found<0){ h->blocked[me]=1; v->pc_=oldpc; return 1; }
            else{
                int slot=(h->head[me]+found)%AMP_MBOX_SLOTS;
                int n=h->len[me][slot];
                if(a2<n) n=(int)a2;
                if(a1<0||a1+n>MEMSZ){ ret=E_INVAL; }         /* buf 越界：不消费也不阻塞 */
                else{
                    for(int i=0;i<n;i++) v->mem_ref[a1+i]=h->data[me][slot][i];
                    for(int k=found;k<h->count[me]-1;k++){
                        int c=(h->head[me]+k)%AMP_MBOX_SLOTS;
                        int nx=(h->head[me]+k+1)%AMP_MBOX_SLOTS;
                        h->src[me][c]=h->src[me][nx];
                        h->len[me][c]=h->len[me][nx];
                        memcpy(h->data[me][c],h->data[me][nx],AMP_MSG_MAX);
                    }
                    h->count[me]--;
                    ret=n;
                }
            }
        }
    } else if(num==SYS_MIPI){
        /* mipi(dst)（ADR-23①）→ 0 | -3：置目标核软中断挂起位（CLINT MSIP
         * 模型：MIE=1 时步末陷入 CAUSE_MSI；MIE=0 挂起待使能） */
        AmpHub*h=v->amp;
        if(!h||a0<0||a0>=h->ncores||!h->cores[a0]) ret=-3;
        else{ ((VM*)h->cores[a0])->irq_mipi=1; ret=0; }
    } else if(num==SYS_TRI_SETJMP){
        /* setjmp 宏在调用者现场调用；a0=jmp_buf。保存 x0..x31 + PC。 */
        if(a0<0||a0+33*WORD_TRYTES>MEMSZ) ret=E_INVAL;
        else{
            for(int i=0;i<NREG;i++) store_word_nl(v,a0+i*WORD_TRYTES,v->reg[i]);
            store_word_nl(v,a0+NREG*WORD_TRYTES,(__uint128_t)v->pc_);
            ret=0;
        }
    } else if(num==SYS_TRI_LONGJMP){
        /* a0=jmp_buf, a1=value；恢复寄存器/PC，ret 写回 a0。 */
        if(a0<0||a0+33*WORD_TRYTES>MEMSZ) ret=E_INVAL;
        else{
            for(int i=0;i<NREG;i++) v->reg[i]=load_word_nl(v,a0+i*WORD_TRYTES);
            v->pc_=(int)load_word_nl(v,a0+NREG*WORD_TRYTES);
            v->halted=0;
            ret=a1?a1:1;
        }
    } else if(num==SYS_EXIT||num==SYS_EXIT_GROUP){v->exit_code=a0&0xFF;v->halted=1;ret=a0;}
    else if(num==SYS_BRK){
        if(trv_tele_on && (a0==-1 || a0==-2 || a0==-3)){
            int pi=(int)(0-a0)-1;
            if(pi>=0 && pi<3){ trv_tele_phase[pi]=(long long)v->brk_ptr; trv_tele_seen[pi]=1; }
            ret=v->brk_ptr;
        } else {
            if(a0==0)ret=v->brk_ptr;
            else if(a0>=v->heap_base&&a0<v->mmap_ptr){
                v->brk_ptr=a0;ret=a0;
                if(trv_tele_on && (long long)v->brk_ptr>trv_tele_peak) trv_tele_peak=(long long)v->brk_ptr;
            }
            else ret=v->brk_ptr;
        }
    } else if(num==SYS_GETPID)ret=1;
    else if(num==SYS_GETTID||num==SYS_SET_TID)ret=1;
    else if(num==SYS_CLOCK){
        /* clk_id=0(CLOCK_REALTIME)→宿主 epoch；其余 clk_id 走 +1ms 单调钟(确定性) */
        if(a0==0&&a1>=0&&a1<MEMSZ-2*WORD_TRYTES){
            store_word(v,a1,(__uint128_t)(uint32_t)time(0));store_word(v,a1+WORD_TRYTES,0);ret=0;
        } else {
            v->clock_nsec+=1000000;
            if(v->clock_nsec>=1000000000){v->clock_nsec-=1000000000;v->clock_sec++;}
            if(a1>=0&&a1<MEMSZ-2*WORD_TRYTES){store_word(v,a1,(__uint128_t)v->clock_sec);store_word(v,a1+WORD_TRYTES,(__uint128_t)v->clock_nsec);ret=0;}
            else ret=E_INVAL;
        }
    } else if(num==SYS_GETRANDOM){
        if(a0>=0&&a0<MEMSZ){
            __int128_t n=a1;if(a0+n>MEMSZ)n=MEMSZ-a0;
            for(__int128_t i=0;i<n;i++){uint32_t x=v->rng_state;x^=(x<<13)&0xFFFFFFFFu;x^=x>>17;x^=(x<<5)&0xFFFFFFFFu;v->rng_state=x;v->mem_ref[a0+i]=x%243;}
            ret=n;
        } else ret=E_INVAL;
    } else if(num==SYS_MMAP){
        __int128_t len=((a1+WORD_TRYTES-1)/WORD_TRYTES)*WORD_TRYTES,addr=v->mmap_ptr-len;  /* word 对齐 */
        if(len>0&&v->brk_ptr<addr){v->mmap_ptr=addr;ret=addr;}else ret=E_NOMEM;
    } else if(num==SYS_LSEEK){
        /* 6.3b：fd≥3 宿主 lseek；whence=Linux 值（0/1/2 两宿同值） */
        if(a0>=3){ __int128_t r=lseek((int)a0,(__int128_t)a1,(int)a2); ret=(r<0)?-1:r; }
        else ret=0;
    } else if(num==SYS_MUNMAP||num==SYS_MPROTECT||num==SYS_FUTEX||num==SYS_YIELD||
              num==SYS_FSTAT||num==SYS_FSTATAT||num==SYS_SIGACTION||
              num==SYS_SIGPROCMASK||num==SYS_SIGRETURN||num==SYS_GETCWD||
              num==SYS_READV||num==SYS_WRITEV) ret=0;
    else if(num==SYS_OPENAT){
        /* 6.3b：dirfd 忽略（AT_FDCWD 口径）；沙箱校验+旗标翻译 */
        char pth[4096];
        if(!vdisk_path(v,a1,pth,sizeof pth)) ret=-2;          /* ENOENT */
        else{
            int hf=host_open_flags((int)a2);
            int fd=open(pth,hf,(int)a2&64?0644:0);
            ret=(fd<0)?-2:fd;
            if(fd>=3){
                int i, slot=-1;
                for(i=0;i<VM_FD_MAX;i++){
                    if(v->fds[i].used && v->fds[i].fd==fd){ slot=i; break; }
                    if(slot<0 && !v->fds[i].used) slot=i;
                }
                if(slot>=0){
                    v->fds[slot].used=1; v->fds[slot].fd=fd;
                    v->fds[slot].flags=(int)a2; v->fds[slot].mode=(int)a2&64?0644:0;
                    strncpy(v->fds[slot].path,pth,sizeof v->fds[slot].path-1);
                    v->fds[slot].path[sizeof v->fds[slot].path-1]=0;
                }
            }
        }
    }
    else if(num==SYS_CLOSE){
        int fd=(int)a0;
        if(fd>=3){
            int i;
            for(i=0;i<VM_FD_MAX;i++)
                if(v->fds[i].used && v->fds[i].fd==fd){ v->fds[i].used=0; break; }
            ret=close(fd);
        } else ret=0;
    }
    else if(num==SYS_UNLINK||num==SYS_UNLINKAT){ /* dirfd 忽略；UNLINKAT a2=AT_REMOVEDIR→rmdir */
        char pth[4096]; __int128_t pa=(num==SYS_UNLINKAT)?a1:a0;
        if(!vdisk_path(v,pa,pth,sizeof pth)) ret=-2;
        else if(num==SYS_UNLINKAT&&(a2&2048)) ret=rmdir(pth)?((errno==ENOENT)?-2:-1):0;
        else ret=unlink(pth)?((errno==ENOENT)?-2:-1):0;
    }
    else if(num==SYS_RENAME||num==SYS_RENAMEAT){
        char op[4096],np[4096];
        __int128_t pa=(num==SYS_RENAMEAT)?a1:a0, pb=(num==SYS_RENAMEAT)?a3:a1;
        if(!vdisk_path(v,pa,op,sizeof op)||!vdisk_path(v,pb,np,sizeof np)) ret=-2;
        else ret=rename(op,np)?((errno==ENOENT)?-2:-1):0;
    }
    else if(num==SYS_UNAME){
        if(a0>=0&&a0<MEMSZ){const char*nm="TriRV";for(int i=0;i<5;i++)v->mem_ref[a0+i]=nm[i]%243;ret=0;}
        else ret=E_INVAL;
    } else ret=E_NOSYS;
    if(canon&&ret<0) ret += ((__int128_t)1<<64);  /* 2^64+v 二进制二补码 */
    v->reg[10]=u(ret);
    return 0;
}

/* ADR-24：CLINT deadline 步末检查——mtime(=steps) ≥ mtimecmp 时挂起 MTIP
 * 并解除武装（诚实重装语义）。在既有 irq_timer 陷入检查之前调用。 */
static inline void vm_tick(VM *v){
    if(!v->halted && (v->csr[CSR_MSTATUS]&MSTATUS_MIE) && v->mtimecmp
       && (__int128_t)v->steps>=(__int128_t)v->mtimecmp){
        v->mtimecmp=0; v->irq_timer=1;
    }
}
/* ---------------- 执行引擎 ---------------- */
static inline void step(VM *v){
    /* PC 是 tryte 地址：槽制按 4*i，流制按偏移表解析。非法目标统一停机。
     * （坑实录：取指块内先推进 pc_ 再取 in 会拿到下一条指令 + 二次推进
     *   ——AMP 调度器走本函数实证自旋，主路径 cg 引擎不受影响。） */
    int si=cvm_fetch_slot(v);
    if(v->halted||si<0){v->halted=1;return;}
    v->slot_hint=si+1;
    Inst *in=&v->prog[si];
    int rd=in->rd,rs1=in->rs1<NREG?in->rs1:0,rs2=in->rs2<NREG?in->rs2:0;
    __int128_t imm=in->imm_s;              /* 带符号：加法/跳转/地址 */
    __uint128_t immu=in->imm_u;            /* 无符号位模式：按位运算 */
    __uint128_t immraw=in->imm_raw;        /* 原始字段：LUI */
    int oldpc=v->pc_;                      /* oldpc 先于推进取值（TC/分支用） */
    int stepw = v->packed? (v->offs[si+1]-v->offs[si]) : (int)in->nslots*4;
    v->pc_ += stepw;
    /* 延迟有符号转换：仅在需要的 handler 内取，ADDI/ADD/SUB 用规范字直接算。 */
    switch(in->op){
        case OP_ADD:v->reg[rd]=u((__int128_t)v->reg[rs1]+(__int128_t)v->reg[rs2]);break;
        case OP_SUB:v->reg[rd]=u((__int128_t)v->reg[rs1]-(__int128_t)v->reg[rs2]);break;
        case OP_MUL:v->reg[rd]=mulmod40_fast(v->reg[rs1],v->reg[rs2]);break; /* 只需低半 mod 3^40 */
        case OP_DIV:{__int128_t a=s(v->reg[rs1]),b=s(v->reg[rs2]);
            if(b==0){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)a,(long long)b,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}   /* 0.1.1b 除零 trap */
            __int128_t q;divmod_word(a,b,&q,NULL);v->reg[rd]=u(q);break;}   /* 无除法器 */
        case OP_REM:{__int128_t a=s(v->reg[rs1]),b=s(v->reg[rs2]);
            if(b==0){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)a,(long long)b,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}   /* 0.1.1b 除零 trap */
            __int128_t r;divmod_word(a,b,NULL,&r);v->reg[rd]=u(r);break;}   /* 无除法器 */
        case OP_MULH:case OP_MULHSU:case OP_MULHU:
            v->reg[rd]=mulh_hi(in->op,v->reg[rs1],v->reg[rs2]);break;  /* 90位高半,无除法 */
        case OP_DIVU:case OP_REMU:{
            __uint128_t av=v->reg[rs1],bv=v->reg[rs2];
            if(bv==0){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)av,(long long)bv,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}  /* 0.1.1b 除零 trap */
            __int128_t q,r;
            divmod_word((__int128_t)av,(__int128_t)bv,&q,&r);  /* 正数幅值,无除法 */
            v->reg[rd]=(in->op==OP_DIVU)?(__uint128_t)q:(__uint128_t)r;
            break;
        }
        case OP_ADDI:v->reg[rd]=u((__int128_t)v->reg[rs1]+imm);break;
        case OP_SLL:{long sh=(long)(umod2187(v->reg[rs2]));v->reg[rd]=shl3(v->reg[rs1],sh);break;}  /* 2187=3^7 常量除数 */
        case OP_SRL:{long sh=(long)(umod2187(v->reg[rs2]));v->reg[rd]=shr3(v->reg[rs1],sh);break;}  /* 无除法器 */
        case OP_SRA:{long sh=(long)(umod2187(v->reg[rs2]));v->reg[rd]=sar3(v->reg[rs1],sh);break;}  /* 算术右移,向零 */
        case OP_SLLI:{long sh=(long)in->imm_raw;v->reg[rd]=shl3(v->reg[rs1],sh);break;}  /* 移位量=无符号7-trit，与Python对齐 */
        case OP_SRLI:{long sh=(long)in->imm_raw;v->reg[rd]=shr3(v->reg[rs1],sh);break;}
        case OP_SRAI:{long sh=(long)in->imm_raw;v->reg[rd]=sar3(v->reg[rs1],sh);break;}
        case OP_SLT:v->reg[rd]=u(s(v->reg[rs1])<s(v->reg[rs2])?1:0);break;
        case OP_SLTU:v->reg[rd]=u(v->reg[rs1]<v->reg[rs2]?1:0);break;
        case OP_SLTI:v->reg[rd]=u(s(v->reg[rs1])<imm?1:0);break;
        case OP_SLTIU:v->reg[rd]=u(v->reg[rs1]<immu?1:0);break;
        /* 三进制寄存器里没有"二进制位"：AND/OR/XOR 一律**逐 trit**。
         *   AND = min（≡ TAND/TMIN）、OR = max（≡ TOR/TMAX）、XOR = (a+b) mod 3。
         * 早先这三条按宿主整数的二进制位运算实现，与 SLL/SRL（×3^k）不同进制，
         * 属实现遗留；2026-11-19 按 §5.1 决议 B 统一到三进制。 */
        case OP_XOR:v->reg[rd]=tritwise(3,v->reg[rs1],v->reg[rs2]);break;
        case OP_OR:v->reg[rd]=tritwise(1,v->reg[rs1],v->reg[rs2]);break;
        case OP_AND:v->reg[rd]=tritwise(0,v->reg[rs1],v->reg[rs2]);break;
        case OP_XORI:v->reg[rd]=tritwise(3,v->reg[rs1],immu);break;
        case OP_ORI:v->reg[rd]=tritwise(1,v->reg[rs1],immu);break;
        case OP_ANDI:v->reg[rd]=tritwise(0,v->reg[rs1],immu);break;
        /* 三进制无预测分支：比较生成平衡三值条件码 t∈{-1,0,+1}（纯算术无控制流），
         * 再由 t 得 cond，最后用位掩码无分支地在 fallthrough 与预计算目标间选择 PC。
         * 全程无 data-dependent 控制流 → CPU 分支预测器无事可做（无预测）。
         * 定义 TRIRV_PREDICTED 可切回传统 if 版本做性能对照。 */
        case OP_BEQ: case OP_BNE: case OP_BLT: case OP_BGE: case OP_BLTU: case OP_BGEU:{
            int lt,gt,cond;
            if(in->op==OP_BLTU||in->op==OP_BGEU){
                lt=(v->reg[rs1]<v->reg[rs2]); gt=(v->reg[rs1]>v->reg[rs2]);
            }else{
                __int128_t a=s(v->reg[rs1]),b=s(v->reg[rs2]);
                lt=(a<b); gt=(a>b);
            }
            int t=gt-lt;                       /* 平衡三值 trit: -1=< , 0== , +1=> */
            switch(in->op){
                case OP_BEQ:  cond=(t==0);break;
                case OP_BNE:  cond=(t!=0);break;
                case OP_BLT:  cond=(t< 0);break;
                case OP_BGE:  cond=(t>=0);break;
                case OP_BLTU: cond=(t< 0);break;
                default:      cond=(t>=0);break; /* BGEU */
            }
#ifdef TRIRV_PREDICTED
            if(cond) v->pc_=in->target;        /* 对照：if 控制流，依赖 CPU 动态预测 */
#else
            int mask=-cond;                     /* cond∈{0,1} → mask∈{0,-1} */
            v->pc_ += mask & (in->target - v->pc_); /* 无预测：纯数据选择 */
#endif
            break;
        }
        case OP_SW:{__int128_t a=s(v->reg[rs1]);store_word(v,a+imm,v->reg[rs2]);snoop_store(v,a+imm,WORD_TRYTES);}break;
        /* ---- F 扩展（P2）：freg 存 TF raw，算术时穿透宿主 FPU ---- */
        case OP_FLW:v->freg[rd]=load_word(v,s(v->reg[rs1])+imm)%MOD_X;break;
        case OP_FSW:{__int128_t a=s(v->reg[rs1]);store_word(v,a+imm,v->freg[rs2]%MOD_X);snoop_store(v,a+imm,WORD_TRYTES);}break;
        case OP_FADD:case OP_FSUB:case OP_FMUL:case OP_FDIV:case OP_FSQRT:{
            /* P3：档位由 funct2 选（0=TF20,1=TF40）；TFFmt 已参数化 bias/max_exp/mant_trits。 */
            TFFmt *fm = in->funct2 ? &v->tf : &v->tf20;
            long me = fm->max_exp;
            __uint128_t x=v->freg[rs1],y=v->freg[rs2];
            if(in->op==OP_FADD)      v->freg[rd]=tf_add(fm,x,y,0,me,POW3)%MOD_X;
            else if(in->op==OP_FSUB) v->freg[rd]=tf_add(fm,x,y,1,me,POW3)%MOD_X;
            else if(in->op==OP_FMUL) v->freg[rd]=tf_mul(fm,x,y,me)%MOD_X;
            else if(in->op==OP_FDIV) v->freg[rd]=tf_divf(fm,x,y,me)%MOD_X;
            else                     v->freg[rd]=tf_sqrt(fm,x,me)%MOD_X;
            break;
        }
        case OP_FMA:{
            TFFmt *fm = in->fma_prec ? &v->tf : &v->tf20;
            v->freg[rd] = tf_fma(fm, v->freg[rs1], v->freg[rs2], v->freg[in->rs3],
                                 in->fma_rm, in->fma_var) % MOD_X;
            break;
        }
        case OP_FEQ:case OP_FLT:case OP_FLE:{
            int opn=(in->op==OP_FEQ)?0:(in->op==OP_FLT?1:2);
            TFFmt *fm = in->funct2 ? &v->tf : &v->tf20;
            v->reg[rd]=u(tf_cmp(fm,v->freg[rs1],v->freg[rs2],opn,fm->max_exp));
            break;
        }
        case OP_FCVTW:{
            TFVal fv=tf_dec(&v->tf,v->freg[rs1],TF40_MAX_EXP);
            double val=fv.sign*fv.mant*pow(3.0,(double)fv.exp3);
            v->reg[rd]=u((__int128_t)llround(val));
            break;
        }
        case OP_FCVTW_T:{
            /* 向零截断（rtz）：C 的 (int) cast / wasm trunc 语义（拍板 2026-11-21） */
            TFVal fv=tf_dec(&v->tf,v->freg[rs1],TF40_MAX_EXP);
            double val=fv.sign*fv.mant*pow(3.0,(double)fv.exp3);
            v->reg[rd]=u((__int128_t)val);   /* C double→整型 cast = 向零截断 */
            break;
        }
        case OP_FCVTF:{
            /* 整数→TF40：整数位精确（旧 double 往返在 3^34 附近丢 1ulp）。 */
            v->freg[rd]=tf_from_i128(&v->tf,s(v->reg[rs1]))%MOD_X;
            break;
        }
        case OP_SB:{__int128_t a=s(v->reg[rs1]);store_tryte(v,a+imm,v->reg[rs2]);snoop_store(v,a+imm,1);}break;
        case OP_SH:{__int128_t a=s(v->reg[rs1]);uint8_t t0;uint64_t hi=divmod243(v->reg[rs2],&t0);store_tryte(v,a+imm,t0);store_tryte(v,a+imm+1,hi);snoop_store(v,a+imm,2);break;}  /* 无除法器 */
        case OP_LRW:case OP_SCw:case OP_AMOADD:case OP_AMOSWAP:case OP_AMOAND:
        case OP_AMOOR:case OP_AMOXOR:case OP_AMOMIN:case OP_AMOMAX:
        case OP_AMOMINU:case OP_AMOMAXU:
            amo_exec(v,in->op,rd,rs1,rs2);break;
        case OP_LW:v->reg[rd]=load_word(v,s(v->reg[rs1])+imm);break;
        /* 与 RISC-V 一致：LB/LH 符号扩展，LBU/LHU 零扩展。
         * char 本身无符号（RISC-V psABI 亦然），编译器对 char 用 LBU，仅 signed char 用 LB。 */
        case OP_LB:v->reg[rd]=tsext(load_tryte(v,s(v->reg[rs1])+imm));break;
        case OP_LBU:v->reg[rd]=u(load_tryte(v,s(v->reg[rs1])+imm));break;
        case OP_LH:{__int128_t a=s(v->reg[rs1]);v->reg[rd]=sx10((__uint128_t)load_tryte(v,a+imm)+(__uint128_t)load_tryte(v,a+imm+1)*243);}break;
        case OP_LHU:{__int128_t a=s(v->reg[rs1]);v->reg[rd]=(__uint128_t)load_tryte(v,a+imm)+(__uint128_t)load_tryte(v,a+imm+1)*243;}break;
        case OP_LW4:{__int128_t a=s(v->reg[rs1]);__uint128_t t=0;for(int k=3;k>=0;k--)t=t*243+load_tryte(v,a+imm+k);v->reg[rd]=sx20(t);break;}  /* __tint2：4-tryte 合成+符号扩展 */
        case OP_SW4:{__int128_t a=s(v->reg[rs1]);__uint128_t w=v->reg[rs2];for(int k=0;k<4;k++){uint8_t tr;w=divmod243(w,&tr);store_tryte(v,a+imm+k,tr);}snoop_store(v,a+imm,4);break;}  /* __tint2：低 20-trit 截断 */
        case OP_TMAX:v->reg[rd]=tritwise(1,v->reg[rs1],v->reg[rs2]);break;
        case OP_TMIN:v->reg[rd]=tritwise(0,v->reg[rs1],v->reg[rs2]);break;
        case OP_TAND:v->reg[rd]=tritwise(0,v->reg[rs1],v->reg[rs2]);break;
        case OP_TOR:v->reg[rd]=tritwise(1,v->reg[rs1],v->reg[rs2]);break;
        case OP_TNOT:v->reg[rd]=tritwise(2,v->reg[rs1],0);break;
        case OP_TNEG:v->reg[rd]=u(-s(v->reg[rs1]));break;
        case OP_TSEXT:v->reg[rd]=tsext(v->reg[rs1]);break;
        case OP_TPACK:{__uint128_t x=v->reg[rs1];uint64_t bn=0,p=1;for(int i=0;i<5;i++){bn+=(uint64_t)(x%3)*p;x/=3;p*=3;}v->reg[rd]=u(div243(bn*256+242)%256);break;}  /* 无除法器 */
        case OP_TUNPACK:{__int128_t byte=v->reg[rs1]%256,res=0;for(int i=0;i<5;i++){byte*=3;int d=(int)((byte>>8)&0xFF);byte&=0xFF;res+=d*POW3[4-i];}v->reg[rd]=u(res);break;}
        case OP_LIT0:v->reg[rd]=tritwise(2,v->reg[rs1],0);break;  /* x^0 ≡ TNOT 词级 */
        case OP_LIT1:v->reg[rd]=tritwise(4,v->reg[rs1],0);break;  /* x^1 循环后继 */
        case OP_LIT2:v->reg[rd]=tritwise(5,v->reg[rs1],0);break;  /* x^2 循环前驱 */
        case OP_TC:{  /* TC v2（T10e 数据拍板）：窗口 t0-t2/s0/s1/a0-a2，
                         sf0 双寄存器 ADDI（rs1_s 在 funct），sf1/2 帧相对（基址 s0） */
            static const int cregs[8]={5,6,7,8,9,10,11,12};
            int r=(rd<8?cregs[rd]:0), sf=in->funct2;   /* ADR-35：reg_s≥8 落 x0 */
            if(sf==0){int r2=(in->rs1<8?cregs[in->rs1]:0); v->reg[r]=u(s(v->reg[r2])+imm);}
            else if(sf==1) v->reg[r]=load_word(v,s(v->reg[8])+imm);
            else if(sf==2) store_word(v,s(v->reg[8])+imm,v->reg[r]);
            else if(sf==3){if(s(v->reg[r])==0)v->pc_=oldpc+(v->packed?1:4)*imm;}
            else if(sf==4){if(s(v->reg[r])!=0)v->pc_=oldpc+(v->packed?1:4)*imm;}
            else if(sf==5){ /* C-J/C-JAL：link 进 rd 槽；链接地址=下一条（流制宽 3） */
                if(in->rd) v->reg[1]=oldpc+(v->packed?3:4);
                v->pc_=oldpc+(v->packed?1:4)*in->imm_s; }
            break;}
        case OP_JAL:v->reg[rd]=v->pc_;v->pc_=in->target;break;
        case OP_JALR:{v->reg[rd]=v->pc_;__int128_t t=s(v->reg[rs1])+imm;v->pc_=cvm_align_target(v,t);if(v->pc_<0)v->halted=1;break;}  /* 槽制向下取整；流制严格命中 */
        case OP_LUI:v->reg[rd]=u((__int128_t)immraw*POW3[7]);break;
        case OP_AUIPC:v->reg[rd]=u((__int128_t)oldpc+(__int128_t)immraw*POW3[7]);break;
        case OP_ECALL:
            if(v->priv==3)syscall_vm(v,oldpc);                  /* M 态直连 syscall（兼容） */
            else take_trap(v,CAUSE_ECALL_U,0,oldpc);            /* U 态陷入 */
            break;
        case OP_EBREAK:take_trap(v,CAUSE_BREAKPOINT,0,oldpc);break;
        case OP_CSRRW:case OP_CSRRS:case OP_CSRRC:
        case OP_CSRRWI:case OP_CSRRSI:case OP_CSRRCI:
        case OP_CSRRW_H:case OP_CSRRS_H:case OP_CSRRC_H:
        case OP_CSRRWI_H:case OP_CSRRSI_H:case OP_CSRRCI_H:
            csr_op(v,in->op,rd,rs1,immraw,oldpc);               /* immraw = CSR 地址（oldpc 供 ADR-64 陷阱） */
            break;
        case OP_MRET:mret(v);break;
        case OP_WFI:break;                                      /* 提示，中断在步末检查 */
        case OP_ILLEGAL:take_trap(v,CAUSE_ILLEGAL,0,oldpc);break;   /* ADR-35 定死口径 */
        default:break;
    }
    v->reg[0]=0;
    v->steps++;
    vm_tick(v);
    /* 异步中断检查：MIE=1 且定时器挂起 -> 陷入（提交后、下一条前），mepc=下一条 PC */
    if(!v->halted && v->irq_timer && (v->csr[CSR_MSTATUS]&MSTATUS_MIE)){
        v->irq_timer=0;
        take_trap(v,((__uint128_t)1<<63)|CAUSE_MTIMER_LO,0,v->pc_);
    }
    /* ADR-23①：核间软中断——同款步末检查；MIE=0 时挂起位保持 */
    if(!v->halted && v->irq_mipi && (v->csr[CSR_MSTATUS]&MSTATUS_MIE)){
        v->irq_mipi=0;
        take_trap(v,((__uint128_t)1<<63)|CAUSE_MSI_LO,0,v->pc_);
    }
}
/* TRV2 流制（B1①）：PC→流内指令序号解析（顺序 hint 快路径 + 二分回退）。
 * 未命中指令起点返回 -1（诚实停机口径——槽制向下取整会把垃圾目标
 * 静默跳到错误指令，流制密度下错位更隐蔽）。 */
static int cvm_fetch_slot(VM *v){
    if(v->packed){
        int si=v->slot_hint;
        if(si>=0&&si<v->nprog&&v->offs[si]==v->pc_) return si;
        if(v->dc){                                  /* 直接映射缓存：跳转目标热路径 */
            int b=v->pc_&(int)v->dc_mask;
            if(v->dc[b].pc==v->pc_) return v->dc[b].si;
        }
        int lo=0,hi=v->nprog-1;
        while(lo<=hi){int m=(lo+hi)/2; if(v->offs[m]<v->pc_)lo=m+1; else hi=m-1;}
        if(lo<v->nprog&&v->offs[lo]==v->pc_){
            if(v->dc){int b=v->pc_&(int)v->dc_mask; v->dc[b].pc=v->pc_; v->dc[b].si=lo;}
            return lo;
        }
        return -1;                                  /* 非指令起点不缓存——每次诚实停机 */
    }
    if(v->pc_<0||v->pc_%4||v->pc_>=(int)4*v->nprog) return -1;
    return v->pc_/4;
}
static int cvm_align_target(VM *v,__int128_t t){
    if(!v->packed) return (int)align_down4(t);
    if(v->dc){                                      /* 命中=已验证的指令起点（JALR 回跳热路径） */
        int b=(int)t&(int)v->dc_mask;
        if(v->dc[b].pc==(int)t&&v->dc[b].si>=0) return (int)t;
    }
    int lo=0,hi=v->nprog-1;
    while(lo<=hi){int m=(lo+hi)/2; if(v->offs[m]<(int)t)lo=m+1; else hi=m-1;}
    if(lo<v->nprog&&v->offs[lo]==(int)t){
        if(v->dc){int b=(int)t&(int)v->dc_mask; v->dc[b].pc=(int)t; v->dc[b].si=lo;}
        return (int)t;
    }
    return -1;
}
/* 3b.4：offs 挂接 + pc→si 缓存分配（容量=2^k ≥ 2·nprog，封顶 64K 项=512KB；
 * fib 类小程序只占几十项，musl busybox 量级也在 L2 内）。进程退出模型：
 * 与 offs 一致不显式释放。 */
static void vm_attach_offs(VM *v,int *offs,int nprog){
    v->packed=(offs!=NULL); v->offs=offs; v->slot_hint=0;
    v->dc=NULL; v->dc_mask=0;
    if(offs==NULL) return;
    unsigned cap=256;
    while(cap<(unsigned)nprog*2u&&cap<65536u) cap<<=1;
    v->dc=malloc(sizeof(*v->dc)*cap);
    for(unsigned i=0;i<cap;i++){v->dc[i].pc=-1;v->dc[i].si=-1;}
    v->dc_mask=cap-1;
}
/* 0.1.21 栈溢出陷阱：栈向上增长，sp 越过 stack_limit 即诚实停机。
 * 旧行为：继续执行踩进堆区，静默破坏 TOKS/AST/函数表（自举编译器
 * 400 层括号→乱码 token、500 项链→duplicate main 实证）。 */
static int stack_overflow(VM *v){
    if(v->reg[2] < (__uint128_t)v->stack_limit) return 0;
    fprintf(stderr,"[TriRV] 栈溢出：sp=%llu 越过上限 %llu（栈区耗尽；exit=135）\n",
            (unsigned long long)v->reg[2], (unsigned long long)v->stack_limit);
    v->exit_code=135; v->halted=1; return 1;
}
static void vm_run(VM *v,long max_steps){
    while(!v->halted&&v->steps<max_steps){
        if(stack_overflow(v)) break;
        step(v);
    }
}

/* ---------------- computed goto（直接线程化）执行引擎 ----------------
 * 消除 switch 的跳转表索引 + 范围检查：goto *dispatch[op] 一次间接跳转直达 handler。
 * 6 个分支用独立标签，避免原 step() 里共享标签后的内层 switch 与 lt/gt 双重比较。
 * 语义逐条对齐 step()；定义 TRIRV_SWITCH 可在 main 中切回传统 switch 版对照。 */
static void vm_run_cg(VM *v, long max_steps){
    static void *const dispatch[] = {
        [OP_ADD]=&&L_ADD,[OP_SUB]=&&L_SUB,[OP_SLL]=&&L_SLL,[OP_SLT]=&&L_SLT,
        [OP_SLTU]=&&L_SLTU,[OP_XOR]=&&L_XOR,[OP_SRL]=&&L_SRL,[OP_SRA]=&&L_SRA,
        [OP_OR]=&&L_OR,[OP_AND]=&&L_AND,[OP_MUL]=&&L_MUL,[OP_DIV]=&&L_DIV,
        [OP_REM]=&&L_REM,[OP_MULH]=&&L_MULH,[OP_MULHSU]=&&L_MULHSU,[OP_MULHU]=&&L_MULHU,
        [OP_DIVU]=&&L_DIVU,[OP_REMU]=&&L_REMU,
        [OP_ADDI]=&&L_ADDI,[OP_SLTI]=&&L_SLTI,[OP_SLTIU]=&&L_SLTIU,
        [OP_XORI]=&&L_XORI,[OP_ORI]=&&L_ORI,[OP_ANDI]=&&L_ANDI,[OP_SLLI]=&&L_SLLI,
        [OP_SRLI]=&&L_SRLI,[OP_SRAI]=&&L_SRAI,[OP_LB]=&&L_LB,[OP_LH]=&&L_LH,
        [OP_LW]=&&L_LW,[OP_LBU]=&&L_LBU,[OP_LHU]=&&L_LHU,[OP_LW4]=&&L_LW4,[OP_SB]=&&L_SB,
        [OP_SH]=&&L_SH,[OP_SW]=&&L_SW,[OP_SW4]=&&L_SW4,[OP_BEQ]=&&L_BEQ,[OP_BNE]=&&L_BNE,
        [OP_BLT]=&&L_BLT,[OP_BGE]=&&L_BGE,[OP_BLTU]=&&L_BLTU,[OP_BGEU]=&&L_BGEU,
        [OP_JAL]=&&L_JAL,[OP_JALR]=&&L_JALR,[OP_LUI]=&&L_LUI,[OP_AUIPC]=&&L_AUIPC,
        [OP_ECALL]=&&L_ECALL,[OP_EBREAK]=&&L_EBREAK,[OP_FENCE]=&&L_NOP,
        [OP_TMIN]=&&L_TMIN,[OP_TMAX]=&&L_TMAX,[OP_TNOT]=&&L_TNOT,[OP_TAND]=&&L_TAND,
        [OP_TOR]=&&L_TOR,[OP_TNEG]=&&L_TNEG,[OP_TSEXT]=&&L_TSEXT,
        [OP_TPACK]=&&L_TPACK,[OP_TUNPACK]=&&L_TUNPACK,
        [OP_LIT0]=&&L_LIT0,[OP_LIT1]=&&L_LIT1,[OP_LIT2]=&&L_LIT2,
        [OP_TC]=&&L_TC,
        [OP_CSRRW]=&&L_CSRRW,[OP_CSRRS]=&&L_CSRRS,[OP_CSRRC]=&&L_CSRRC,
        [OP_CSRRW_H]=&&L_CSRRW,[OP_CSRRS_H]=&&L_CSRRS,[OP_CSRRC_H]=&&L_CSRRC,
        [OP_CSRRWI_H]=&&L_CSRRWI,[OP_CSRRSI_H]=&&L_CSRRSI,[OP_CSRRCI_H]=&&L_CSRRCI,
        [OP_CSRRWI]=&&L_CSRRWI,[OP_CSRRSI]=&&L_CSRRSI,[OP_CSRRCI]=&&L_CSRRCI,
        [OP_MRET]=&&L_MRET,[OP_WFI]=&&L_WFI,
        [OP_LRW]=&&L_LRW,[OP_SCw]=&&L_SCw,[OP_AMOADD]=&&L_AMOADD,
        [OP_AMOSWAP]=&&L_AMOSWAP,[OP_AMOAND]=&&L_AMOAND,[OP_AMOOR]=&&L_AMOOR,
        [OP_AMOXOR]=&&L_AMOXOR,[OP_AMOMIN]=&&L_AMOMIN,[OP_AMOMAX]=&&L_AMOMAX,
        [OP_AMOMINU]=&&L_AMOMINU,[OP_AMOMAXU]=&&L_AMOMAXU,
        [OP_FADD]=&&L_FADD,[OP_FSUB]=&&L_FSUB,[OP_FMUL]=&&L_FMUL,
        [OP_FDIV]=&&L_FDIV,[OP_FSQRT]=&&L_FSQRT,[OP_FLW]=&&L_FLW,[OP_FSW]=&&L_FSW,
        [OP_FEQ]=&&L_FEQ,[OP_FLT]=&&L_FLT,[OP_FLE]=&&L_FLE,
        [OP_FCVTW]=&&L_FCVTW,[OP_FCVTW_T]=&&L_FCVTW_T,[OP_FCVTF]=&&L_FCVTF,
        [OP_FMA]=&&L_FMA,
        [OP_NOP]=&&L_NOP,[OP_ILLEGAL]=&&L_ILLEGAL,
#ifdef TRIRV_NOPRUN
        [OP_NOPRUN]=&&L_NOPRUN,
#endif
    };
    Inst *in; int rd,rs1,rs2,oldpc,next_si,next_pc;
    __int128_t imm; __uint128_t immu,immraw;

    { int si=cvm_fetch_slot(v);
      if(v->halted||si<0){v->halted=1;return;}          /* PC=tryte 地址（流制按偏移表解析） */
      v->slot_hint=si+1;
      in=&v->prog[si]; oldpc=v->pc_;
      int stepw = v->packed? (v->offs[si+1]-v->offs[si]) : (int)in->nslots*4;
      v->pc_+= stepw;
      next_si = v->packed? si+1 : si + (int)in->nslots;
      next_pc = v->packed? v->offs[next_si] : oldpc+stepw; }
    SNAP_TICK(v,in,oldpc);
    if (__builtin_expect(v->halted,0)) goto L_DONE;
    DBG_TICK(v,in,oldpc);
    if (__builtin_expect(v->halted,0)) goto L_DONE;
    rd=in->rd; rs1=in->rs1<NREG?in->rs1:0; rs2=in->rs2<NREG?in->rs2:0;
    imm=in->imm_s; immu=in->imm_u; immraw=in->imm_raw;
    goto *dispatch[in->op];

#define NEXT() do { SNAP_TICK(v,in,oldpc); if (__builtin_expect(v->halted,0)) goto L_DONE; DBG_TICK(v,in,oldpc); if (__builtin_expect(v->halted,0)) goto L_DONE; TRI_PROF_TICK(v,in); v->reg[0]=0; v->steps++; \
    vm_tick(v); \
    if(__builtin_expect(v->irq_timer&&(v->csr[CSR_MSTATUS]&MSTATUS_MIE),0)){ \
        v->irq_timer=0; take_trap(v,((__uint128_t)1<<63)|CAUSE_MTIMER_LO,0,v->pc_); \
    } \
    if(__builtin_expect(v->irq_mipi&&(v->csr[CSR_MSTATUS]&MSTATUS_MIE),0)){ \
        v->irq_mipi=0; take_trap(v,((__uint128_t)1<<63)|CAUSE_MSI_LO,0,v->pc_); \
    } \
    if(__builtin_expect(v->reg[2]>=(__uint128_t)v->stack_limit,0)&&stack_overflow(v)) goto L_DONE; \
    { int si; \
      if (__builtin_expect(v->pc_==next_pc && next_si<v->nprog, 1)) { \
          si=next_si; \
      } else { \
          si=cvm_fetch_slot(v); \
      } \
      if(v->halted||si<0||v->steps>=max_steps) goto L_DONE;   /* PC=tryte 地址（流制按偏移表解析） */ \
      v->slot_hint=si; \
      in=&v->prog[si]; oldpc=v->pc_; \
      int stepw = v->packed? (v->offs[si+1]-v->offs[si]) : (int)in->nslots*4; \
      v->pc_+= stepw; \
      next_si = v->packed? si+1 : si + (int)in->nslots; \
      next_pc = v->packed? v->offs[next_si] : oldpc+stepw; } \
    rd=in->rd; rs1=in->rs1<NREG?in->rs1:0; rs2=in->rs2<NREG?in->rs2:0; \
    imm=in->imm_s; immu=in->imm_u; immraw=in->imm_raw; \
    goto *dispatch[in->op]; } while(0)
#ifdef TRIRV_PREDICTED
#define BRANCH(c) do { int cond=(c); \
    if(cond) v->pc_=in->target; \
    NEXT(); } while(0)
#else
#define BRANCH(c) do { int cond=(c); \
    int mask=-cond; v->pc_+=mask&(in->target-v->pc_); \
    NEXT(); } while(0)
#endif

L_ADD:   { __int128_t r=(__int128_t)v->reg[rs1]+(__int128_t)v->reg[rs2]; TRI_PROF_ADD(r); v->reg[rd]=u(r); } NEXT();
L_SUB:   { __int128_t a=s(v->reg[rs1]),b=s(v->reg[rs2]),r=a-b; TRI_PROF_SUB(a,b,r); v->reg[rd]=u((__int128_t)v->reg[rs1]-(__int128_t)v->reg[rs2]); } NEXT();
L_MUL:   TRI_PROF_MUL(v->reg[rs1],v->reg[rs2]); v->reg[rd]=mulmod40_fast(v->reg[rs1],v->reg[rs2]); NEXT(); /* 只需低半 mod 3^40 */
L_DIV:   {__int128_t a=s(v->reg[rs1]),b=s(v->reg[rs2]);if(b==0){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)a,(long long)b,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}   /* 0.1.1b 除零 trap */
            __int128_t q;divmod_word(a,b,&q,NULL);v->reg[rd]=u(q);} NEXT();          /* 无除法器 */
L_REM:   {__int128_t a=s(v->reg[rs1]),b=s(v->reg[rs2]);if(b==0){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)a,(long long)b,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}   /* 0.1.1b 除零 trap */
            __int128_t r;divmod_word(a,b,NULL,&r);v->reg[rd]=u(r);} NEXT();          /* 无除法器 */
L_MULH:   v->reg[rd]=mulh_hi(in->op,v->reg[rs1],v->reg[rs2]); NEXT();
L_MULHSU: v->reg[rd]=mulh_hi(in->op,v->reg[rs1],v->reg[rs2]); NEXT();
L_MULHU:  v->reg[rd]=mulh_hi(in->op,v->reg[rs1],v->reg[rs2]); NEXT();
L_DIVU:   {__uint128_t av=v->reg[rs1],bv=v->reg[rs2];TRI_PROF_DIVREM(av,bv,1);if(!bv){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)av,(long long)bv,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}   /* 0.1.1b 除零 trap */
           else{__int128_t q;divmod_word((__int128_t)av,(__int128_t)bv,&q,NULL);v->reg[rd]=(__uint128_t)q;}} NEXT();
L_REMU:   {__uint128_t av=v->reg[rs1],bv=v->reg[rs2];TRI_PROF_DIVREM(av,bv,0);if(!bv){fprintf(stderr,"[div0] pc=%d a=%lld b=%lld ra=%d\n",v->pc_,(long long)av,(long long)bv,(int)v->reg[1]);v->exit_code=136;v->halted=1;return;}   /* 0.1.1b 除零 trap */
           else{__int128_t r;divmod_word((__int128_t)av,(__int128_t)bv,NULL,&r);v->reg[rd]=(__uint128_t)r;}} NEXT();
L_ADDI:  { __int128_t r=(__int128_t)v->reg[rs1]+imm; TRI_PROF_ADDI(r); v->reg[rd]=u(r); } NEXT();
L_SLL:   {long sh=(long)(umod2187(v->reg[rs2]));v->reg[rd]=shl3(v->reg[rs1],sh);} NEXT();          /* 2187=3^7 常量除数 */
L_SRL:   {long sh=(long)(umod2187(v->reg[rs2]));v->reg[rd]=shr3(v->reg[rs1],sh);} NEXT();          /* 无除法器 */
L_SRA:   {long sh=(long)(umod2187(v->reg[rs2]));v->reg[rd]=sar3(v->reg[rs1],sh);} NEXT();          /* 算术右移,向零 */
L_SLLI:  {long sh=(long)immraw;v->reg[rd]=shl3(v->reg[rs1],sh);} NEXT();  /* 移位量=无符号7-trit */
L_SRLI:  {long sh=(long)immraw;v->reg[rd]=shr3(v->reg[rs1],sh);} NEXT();
L_SRAI:  {long sh=(long)immraw;v->reg[rd]=sar3(v->reg[rs1],sh);} NEXT();
L_SLT:   v->reg[rd]=u(s(v->reg[rs1])<s(v->reg[rs2])?1:0); NEXT();
L_SLTU:  v->reg[rd]=u(v->reg[rs1]<v->reg[rs2]?1:0); NEXT();
L_SLTI:  v->reg[rd]=u(s(v->reg[rs1])<imm?1:0); NEXT();
L_SLTIU: v->reg[rd]=u(v->reg[rs1]<immu?1:0); NEXT();
L_XOR:   v->reg[rd]=tritwise(3,v->reg[rs1],v->reg[rs2]); NEXT();
L_OR:    v->reg[rd]=tritwise(1,v->reg[rs1],v->reg[rs2]); NEXT();
L_AND:   v->reg[rd]=tritwise(0,v->reg[rs1],v->reg[rs2]); NEXT();
L_XORI:  v->reg[rd]=tritwise(3,v->reg[rs1],immu); NEXT();
L_ORI:   v->reg[rd]=tritwise(1,v->reg[rs1],immu); NEXT();
L_ANDI:  v->reg[rd]=tritwise(0,v->reg[rs1],immu); NEXT();
L_LB:    v->reg[rd]=tsext(load_tryte(v,s(v->reg[rs1])+imm)); NEXT();
L_LBU:   v->reg[rd]=u(load_tryte(v,s(v->reg[rs1])+imm)); NEXT();
L_LH:    {__int128_t a=s(v->reg[rs1]);v->reg[rd]=sx10((__uint128_t)load_tryte(v,a+imm)+(__uint128_t)load_tryte(v,a+imm+1)*243);} NEXT();
L_LHU:   {__int128_t a=s(v->reg[rs1]);v->reg[rd]=(__uint128_t)load_tryte(v,a+imm)+(__uint128_t)load_tryte(v,a+imm+1)*243;} NEXT();
L_LW:    {__int128_t a=s(v->reg[rs1]);TRI_PROF_LOAD(a+imm,v->steps); v->reg[rd]=load_word(v,a+imm);} NEXT();
L_SB:    {__int128_t a=s(v->reg[rs1]);store_tryte(v,a+imm,v->reg[rs2]);snoop_store(v,a+imm,1);} NEXT();
L_SH:    {__int128_t a=s(v->reg[rs1]);uint8_t t0;uint64_t hi=divmod243(v->reg[rs2],&t0);store_tryte(v,a+imm,t0);store_tryte(v,a+imm+1,hi);snoop_store(v,a+imm,2);} NEXT();  /* 无除法器 */
L_SW:    {__int128_t a=s(v->reg[rs1]);store_word(v,a+imm,v->reg[rs2]);snoop_store(v,a+imm,WORD_TRYTES); TRI_PROF_STORE(a+imm,v->steps);} NEXT();
L_LW4:   {__int128_t a=s(v->reg[rs1]);__uint128_t t=0;for(int k=3;k>=0;k--)t=t*243+load_tryte(v,a+imm+k);v->reg[rd]=sx20(t);} NEXT();   /* __tint2：4-tryte 合成+符号扩展 */
L_SW4:   {__int128_t a=s(v->reg[rs1]);__uint128_t w=v->reg[rs2];for(int k=0;k<4;k++){uint8_t tr;w=divmod243(w,&tr);store_tryte(v,a+imm+k,tr);}snoop_store(v,a+imm,4);} NEXT();  /* __tint2：低 20-trit 截断 */
L_LRW:   amo_exec(v,OP_LRW,rd,rs1,rs2); NEXT();
L_SCw:   amo_exec(v,OP_SCw,rd,rs1,rs2); NEXT();
L_AMOADD:amo_exec(v,OP_AMOADD,rd,rs1,rs2); NEXT();
L_AMOSWAP:amo_exec(v,OP_AMOSWAP,rd,rs1,rs2); NEXT();
L_AMOAND:amo_exec(v,OP_AMOAND,rd,rs1,rs2); NEXT();
L_AMOOR: amo_exec(v,OP_AMOOR,rd,rs1,rs2); NEXT();
L_AMOXOR:amo_exec(v,OP_AMOXOR,rd,rs1,rs2); NEXT();
L_AMOMIN:amo_exec(v,OP_AMOMIN,rd,rs1,rs2); NEXT();
L_AMOMAX:amo_exec(v,OP_AMOMAX,rd,rs1,rs2); NEXT();
L_AMOMINU:amo_exec(v,OP_AMOMINU,rd,rs1,rs2); NEXT();
L_AMOMAXU:amo_exec(v,OP_AMOMAXU,rd,rs1,rs2); NEXT();
/* F 扩展（P2/P3）：与 step() 同语义；算术/比较档位由 in->funct2 选（0=TF20,1=TF40） */
L_FLW:   v->freg[rd]=load_word(v,s(v->reg[rs1])+imm)%MOD_X; NEXT();
L_FSW:   {__int128_t a=s(v->reg[rs1]);store_word(v,a+imm,v->freg[rs2]%MOD_X);snoop_store(v,a+imm,WORD_TRYTES);} NEXT();
L_FADD:  {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->freg[rd]=tf_add(fm,v->freg[rs1],v->freg[rs2],0,fm->max_exp,POW3)%MOD_X;} NEXT();
L_FSUB:  {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->freg[rd]=tf_add(fm,v->freg[rs1],v->freg[rs2],1,fm->max_exp,POW3)%MOD_X;} NEXT();
L_FMUL:  {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->freg[rd]=tf_mul(fm,v->freg[rs1],v->freg[rs2],fm->max_exp)%MOD_X;} NEXT();
L_FDIV:  {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->freg[rd]=tf_divf(fm,v->freg[rs1],v->freg[rs2],fm->max_exp)%MOD_X;} NEXT();
L_FSQRT: {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->freg[rd]=tf_sqrt(fm,v->freg[rs1],fm->max_exp)%MOD_X;} NEXT();
L_FEQ:   {TFFmt*fm=in->funct2?&v->tf:&v->tf20;  v->reg[rd]=u(tf_cmp(fm,v->freg[rs1],v->freg[rs2],0,fm->max_exp));} NEXT();
L_FLT:   {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->reg[rd]=u(tf_cmp(fm,v->freg[rs1],v->freg[rs2],1,fm->max_exp));} NEXT();
L_FLE:   {TFFmt*fm=in->funct2?&v->tf:&v->tf20; v->reg[rd]=u(tf_cmp(fm,v->freg[rs1],v->freg[rs2],2,fm->max_exp));} NEXT();
L_FCVTW: {TFVal fv=tf_dec(&v->tf,v->freg[rs1],TF40_MAX_EXP);
          double val=fv.sign*fv.mant*pow(3.0,(double)fv.exp3);
          v->reg[rd]=u((__int128_t)llround(val));} NEXT();
L_FCVTW_T: { v->reg[rd]=u(tf_to_i128_trunc(&v->tf,v->freg[rs1],TF40_MAX_EXP)); } NEXT();   /* rtz：C cast，整数精确 */
L_FCVTF: { v->freg[rd]=tf_from_i128(&v->tf,s(v->reg[rs1]))%MOD_X;  } NEXT();   /* 整数位精确 */
L_FMA:   { TFFmt *fm = in->fma_prec ? &v->tf : &v->tf20;
           v->freg[rd]=tf_fma(fm,v->freg[rs1],v->freg[rs2],v->freg[in->rs3],
                              in->fma_rm,in->fma_var)%MOD_X; } NEXT();
L_BEQ:   BRANCH(s(v->reg[rs1])==s(v->reg[rs2]));
L_BNE:   BRANCH(s(v->reg[rs1])!=s(v->reg[rs2]));
L_BLT:   BRANCH(s(v->reg[rs1])<s(v->reg[rs2]));
L_BGE:   BRANCH(s(v->reg[rs1])>=s(v->reg[rs2]));
L_BLTU:  BRANCH(v->reg[rs1]<v->reg[rs2]);
L_BGEU:  BRANCH(v->reg[rs1]>=v->reg[rs2]);
L_JAL:   v->reg[rd]=v->pc_;v->pc_=in->target; NEXT();
L_JALR:  {v->reg[rd]=v->pc_;__int128_t t=s(v->reg[rs1])+imm;v->pc_=cvm_align_target(v,t);if(v->pc_<0)v->halted=1;} NEXT();  /* 目标按 tryte 对齐 */
L_LUI:   v->reg[rd]=u((__int128_t)immraw*POW3[7]); NEXT();
L_AUIPC: v->reg[rd]=u((__int128_t)oldpc+(__int128_t)immraw*POW3[7]); NEXT();
L_ECALL: if(v->priv==3)syscall_vm(v,oldpc); else take_trap(v,CAUSE_ECALL_U,0,oldpc); NEXT();
L_EBREAK: take_trap(v,CAUSE_BREAKPOINT,0,oldpc); NEXT();
L_TMIN:  v->reg[rd]=tritwise(0,v->reg[rs1],v->reg[rs2]); NEXT();
L_TMAX:  v->reg[rd]=tritwise(1,v->reg[rs1],v->reg[rs2]); NEXT();
L_TAND:  v->reg[rd]=tritwise(0,v->reg[rs1],v->reg[rs2]); NEXT();
L_TOR:   v->reg[rd]=tritwise(1,v->reg[rs1],v->reg[rs2]); NEXT();
L_TNOT:  v->reg[rd]=tritwise(2,v->reg[rs1],0); NEXT();
L_TNEG:  v->reg[rd]=u(-s(v->reg[rs1])); NEXT();
L_TSEXT: v->reg[rd]=tsext(v->reg[rs1]); NEXT();
L_TPACK: {__uint128_t x=v->reg[rs1];uint64_t bn=0,p=1;for(int i=0;i<5;i++){bn+=(uint64_t)(x%3)*p;x/=3;p*=3;}v->reg[rd]=u(div243(bn*256+242)%256);} NEXT();  /* 无除法器 */
L_TUNPACK:{__int128_t byte=v->reg[rs1]%256,res=0;for(int i=0;i<5;i++){byte*=3;int d=(int)((byte>>8)&0xFF);byte&=0xFF;res+=d*POW3[4-i];}v->reg[rd]=u(res);} NEXT();
L_LIT0:  v->reg[rd]=tritwise(2,v->reg[rs1],0); NEXT();   /* x^0 ≡ TNOT 词级 */
L_LIT1:  v->reg[rd]=tritwise(4,v->reg[rs1],0); NEXT();   /* x^1 循环后继 */
L_LIT2:  v->reg[rd]=tritwise(5,v->reg[rs1],0); NEXT();   /* x^2 循环前驱 */
L_TC:    {  /* TC v2：与 switch 路径同语义（窗口/帧相对口径见 switch 注释） */
             static const int cregs[8]={5,6,7,8,9,10,11,12};
             int r=(in->rd<8?cregs[in->rd]:0), sf=in->funct2;   /* ADR-35：reg_s≥8 落 x0 */
             if(sf==0){int r2=(in->rs1<8?cregs[in->rs1]:0); v->reg[r]=u(s(v->reg[r2])+imm);}
             else if(sf==1) v->reg[r]=load_word(v,s(v->reg[8])+imm);
             else if(sf==2) store_word(v,s(v->reg[8])+imm,v->reg[r]);
             else if(sf==3){if(s(v->reg[r])==0)v->pc_=oldpc+(v->packed?1:4)*imm;}
             else if(sf==4){if(s(v->reg[r])!=0)v->pc_=oldpc+(v->packed?1:4)*imm;}
             else if(sf==5){ if(in->rd) v->reg[1]=oldpc+(v->packed?3:4);
                v->pc_=oldpc+(v->packed?1:4)*in->imm_s; }
         } NEXT();
/* 坑实录：此处必须传 in->op——.H 高区形态复用同一标签（dispatch 表映射），
 * 硬编码基础操作码会让 .H 归一化失效（高区 CSR 单实例静默读 0；
 * AMP 的 switch 引擎传 in->op 故仅 AMP 命中——双引擎各验一处的实证坑）。
 * 批次 5 mtime/mtimecmp 拦截暴露。 */
L_CSRRW: csr_op(v,in->op,rd,rs1,immraw,oldpc); NEXT();
L_CSRRS: csr_op(v,in->op,rd,rs1,immraw,oldpc); NEXT();
L_CSRRC: csr_op(v,in->op,rd,rs1,immraw,oldpc); NEXT();
L_CSRRWI:csr_op(v,in->op,rd,rs1,immraw,oldpc); NEXT();
L_CSRRSI:csr_op(v,in->op,rd,rs1,immraw,oldpc); NEXT();
L_CSRRCI:csr_op(v,in->op,rd,rs1,immraw,oldpc); NEXT();
L_MRET:  mret(v); NEXT();
L_WFI:   NEXT();
L_NOP:   NEXT();
#ifdef TRIRV_NOPRUN
L_NOPRUN: {
    long skip = ((long)in->target - (long)oldpc) / 4;
    /* 仅在没有待处理定时器/软中断且不会越过 -m 预算时融合；
       否则逐条执行 NOP，保持 IRQ/预算的逐拍语义。 */
    if (__builtin_expect(skip > 1 && v->mtimecmp == 0 && v->irq_timer == 0 &&
                         v->irq_mipi == 0 && v->steps <= max_steps - skip, 1)) {
        v->steps += skip - 1;          /* NEXT 再 +1，总数仍等于 skip */
        v->pc_ = in->target;
    }
    NEXT();
}
#endif
L_ILLEGAL: take_trap(v,CAUSE_ILLEGAL,0,oldpc); NEXT();   /* ADR-35 定死口径 */
L_DONE:  ;
#undef BRANCH
#undef NEXT
}

/* ---------------- 加载 / 初始化 ---------------- */
static int load_trv(const char *path,Inst **out_prog,int *out_n,uint8_t segmem[MEMSZ],int **out_offs){
    FILE *f=fopen(path,"rb");if(!f){fprintf(stderr,"无法打开 %s\n",path);return -1;}
    char magic[4];if(fread(magic,1,4,f)!=4){fclose(f);return -1;}
    *out_offs=NULL;
    if(!memcmp(magic,"TRV2",4)){
        /* ---- TRV2 tryte 流（B1① 正式化）：变长指令 + tryte delta 跳转 ---- */
        uint32_t ver,n_trytes,n_seg;
        if(fread(&ver,4,1,f)!=1||fread(&n_trytes,4,1,f)!=1||fread(&n_seg,4,1,f)!=1){fclose(f);return -1;}
        uint8_t *st=malloc(n_trytes?n_trytes:1);
        if(fread(st,1,n_trytes,f)!=n_trytes){fprintf(stderr,"TRV2 流截断\n");fclose(f);return -1;}
        /* 预扫宽度表 */
        int cap=64,ni=0;int *offs=malloc(sizeof(int)*(cap+1));
        uint32_t p=0;
        while(p<n_trytes){
            int first=st[p]%27;
            int w=(first==26)?8:(first==23)?3:4;
            if(p+(uint32_t)w>n_trytes){fprintf(stderr,"TRV2 流截断\n");free(st);free(offs);fclose(f);return -1;}
            if(ni>=cap){cap*=2;offs=realloc(offs,sizeof(int)*(cap+1));}
            offs[ni++]=(int)p; p+=(uint32_t)w;
        }
        offs[ni]=(int)n_trytes;
        Inst *prog=malloc(sizeof(Inst)*(size_t)(ni?ni:1));
        for(int i=0;i<ni;i++){
            int f=st[offs[i]]%27;
            int w=(f==26)?8:(f==23)?3:4;
            if(f==26){
                __uint128_t raw=0,pw=1;             /* 40-trit 长指令 = 8 tryte */
                for(int j=0;j<8;j++){raw+=(__uint128_t)st[offs[i]+j]*pw;pw*=243;}
                prog[i]=decode_long(raw);
            } else {
                uint32_t raw=0,pw=1;                /* 词 = Σ tryte*243^j（每 tryte 5 trit） */
                for(int j=0;j<w;j++){raw+=(uint32_t)st[offs[i]+j]*pw;pw*=243;}
                prog[i]=decode_one(raw);
            }
            /* TRV2 跳转 imm 已是 tryte delta：pcrel 目标 = 自身偏移 + imm */
            if(is_pcrel(prog[i].op)) prog[i].target=offs[i]+(int)prog[i].imm_s;
        }
        free(st);
        for(uint32_t s=0;s<n_seg;s++){
            uint32_t addr,len;fread(&addr,4,1,f);fread(&len,4,1,f);
            if(addr+len<=MEMSZ)fread(segmem+addr,1,len,f);else fseek(f,len,SEEK_CUR);
        }
        fclose(f);
        *out_prog=prog;*out_n=ni;*out_offs=offs;
        return 0;
    }
    if(memcmp(magic,"TRV1",4)){fprintf(stderr,"非 TRV1/TRV2 格式\n");fclose(f);return -1;}
    uint32_t ver,n_inst,n_seg;fread(&ver,4,1,f);fread(&n_inst,4,1,f);fread(&n_seg,4,1,f);
    Inst *prog=malloc(sizeof(Inst)*(size_t)(n_inst?n_inst:1));
    for(uint32_t i=0;i<n_inst;){
        uint32_t raw;
        if(fread(&raw,4,1,f)!=1){fprintf(stderr,"TRV1 指令截断\n");free(prog);fclose(f);return -1;}
        if((raw % 27u)==26u){
            /* ADR-63 长指令：TRV1 槽制占连续两个 32-bit 槽（低/高 20 trit）。 */
            uint32_t hi=0;
            if(i+1>=n_inst || fread(&hi,4,1,f)!=1){
                fprintf(stderr,"TRV1 长指令缺高半字\n");free(prog);fclose(f);return -1;
            }
            __uint128_t lraw=(__uint128_t)(raw % (uint32_t)POW3[20])
                            +(__uint128_t)(hi % (uint32_t)POW3[20])*POW3[20];
            prog[i]=decode_long(lraw);
            i++;
            if(i<n_inst){memset(&prog[i],0,sizeof(Inst));prog[i].op=OP_ILLEGAL;prog[i].nslots=1;i++;}
        } else {
            prog[i]=decode_one(raw);
            /* PC 是 tryte 地址：槽目标 (i+imm_s) 需 *4 转为 tryte 地址 */
            if(is_pcrel(prog[i].op)) prog[i].target=((int)i+(int)prog[i].imm_s)*4;
            i++;
        }
    }
#if defined(TRIRV_NOPRUN) && !defined(TRIRV_SWITCH)
    /* 加载期 NOP 段折叠（TRV1）：ADDI x0,x0,0 不改任何状态。
       每个段内槽都指向段尾；执行到任意槽都直接 pc=段尾，steps 仍按
       原架构步数累加（见 L_NOPRUN），不改变 mtime / -m 预算语义。
       仅在未武装定时器时融合；否则退回逐条 NOP。 */
    for (uint32_t i = 0; i < n_inst; ) {
        Inst *p = &prog[i];
        if (p->op == OP_ADDI && p->rd == 0 && p->rs1 == 0 && p->imm_s == 0) {
            uint32_t j = i + 1;
            while (j < n_inst) {
                Inst *q = &prog[j];
                if (!(q->op == OP_ADDI && q->rd == 0 && q->rs1 == 0 && q->imm_s == 0))
                    break;
                j++;
            }
            if (j - i > 1) {
                for (uint32_t k = i; k < j; k++) {
                    prog[k].op = OP_NOPRUN;
                    prog[k].target = (int)(j * 4);
                }
            }
            i = j;
        } else {
            i++;
        }
    }
#endif
    for(uint32_t s=0;s<n_seg;s++){
        uint32_t addr,len;fread(&addr,4,1,f);fread(&len,4,1,f);
        if(addr+len<=MEMSZ)fread(segmem+addr,1,len,f);else fseek(f,len,SEEK_CUR);
    }
    fclose(f);*out_prog=prog;*out_n=(int)n_inst;return 0;
}
static void vm_init_ex(VM *v,Inst *prog,int n,uint8_t *segmem,uint8_t *stdin_data,size_t stdin_len,
                       uint8_t *shared_mem,SharedSync *sync,int gargc,char **gargv){
    memset(v,0,sizeof(*v));
    v->mem_ref=shared_mem?shared_mem:v->mem;   /* 必须在 memset 之后设置 */
    v->shared=shared_mem?1:0; v->sync=sync;
    v->prog=prog;v->nprog=n;v->reg[2]=262144;
    if(!shared_mem) memcpy(v->mem_ref,segmem,MEMSZ);  /* 共享镜像已由调用方初始化一次，避免逐核清零 */
    /* 0.1.21：栈 262144..16 MiB（自举编译器深递归需要），堆 16 MiB 起。
       旧布局堆基 512 KiB → 栈仅 256 KiB：400 层括号/500 项链式表达式
       即踩进堆区静默破坏 TOKS/AST（stage2 语料差分实证）。实测解析/
       生成约 2.1 KB/层，AST_DEPTH_MAX=4096 峰值 ≈8.6 MiB，16 MiB 留
       约 2× 余量；堆仍有 ~48 MiB（stage2 编译自身需 >32 MiB，实测）。 */
    v->heap_base=1<<24;v->brk_ptr=v->heap_base;v->mmap_ptr=MEMSZ-(1<<16);
    trv_watch_init(); trv_rcatch_init();
    v->stack_limit=v->heap_base-(1<<16);   /* 栈耗尽安全带：留 64K 不碰堆 */
    /* 未初始化读取探针：默认关闭；TRV_STACK_POISON / TRV_HEAP_POISON
       用指定字节预填 guest 栈/堆，比较不同填充下的产物 SHA。 */
    if (!shared_mem) {
        const char *ps = getenv("TRV_STACK_POISON");
        const char *ph = getenv("TRV_HEAP_POISON");
        if (ps && *ps) {
            unsigned long pv = strtoul(ps, NULL, 0) & 255;
            memset(v->mem_ref + 262144, (int)pv,
                   (size_t)(v->stack_limit - 262144));
        }
        if (ph && *ph) {
            unsigned long pv = strtoul(ph, NULL, 0) & 255;
            memset(v->mem_ref + v->heap_base, (int)pv,
                   (size_t)(v->mmap_ptr - v->heap_base));
        }
    }
    v->clock_sec=0;v->clock_nsec=0;v->rng_state=0x12345678;v->next_fd=3;
    v->priv=3;v->irq_timer=0;memset(v->csr,0,sizeof(v->csr));   /* Zicsr: 复位 M 态, CSR 清零 */
    v->lr_addr=-1;v->lr_valid=0;v->lr_version=0;                /* A 扩展保留集复位 */
    tf40_init(&v->tf,POW3);                                     /* F 扩展：TF40 格式常量（float.h tf40_init 已按 TF40 填参） */
    tf20_init(&v->tf20,POW3);                                   /* P3：TF20 格式常量（wasm f32 档位） */
    v->stdin_data=stdin_data;v->stdin_len=stdin_len;v->stdin_pos=0;
    /* ---- crt0 进程信息（零页固定地址）----
     * 本 VM 栈向上生长（ADDI sp,sp,+frame），RISC-V Linux 的"sp 指向 argc"
     * 惯例会立刻被第一帧覆盖，故放零页固定地址。这是栈方向决定的必要偏差：
     *   [0..7]   argc（1 字 = 8 tryte）
     *   [8..15]  argv 数组首地址（数组放 mmap 区之上的高地址带）
     *   [16..23] envp（NULL：本 VM 无环境变量）
     * argv 数组：argc+1 个字（argv[argc]=NULL 结尾），每个元素指向
     * 对应参数字符串（同样在高地址带，按 8 tryte 对齐，NUL 结尾）。 */
    if(gargc>0&&gargv){
        __int128_t base=v->mmap_ptr-16;         /* 参数区顶部（mmap 之下） */
        __int128_t arr=base-(__int128_t)(gargc+1)*WORD_TRYTES;   /* argv 数组（字对齐天然成立） */
        arr=((arr)/WORD_TRYTES)*WORD_TRYTES;
        store_word_nl(v,0,(__uint128_t)gargc);
        store_word_nl(v,WORD_TRYTES,(__uint128_t)arr);
        store_word_nl(v,2*WORD_TRYTES,0);       /* envp=NULL */
        __int128_t sp=arr-(__int128_t)gargc*WORD_TRYTES*12;  /* 字符串区：每参数最多 WORD_TRYTES*12 tryte */
        int argv8=getenv("TRV_ARGV8")!=0;          /* binary_c：每字符 [lo,hi] */
        if(argv8) sp=arr-(__int128_t)gargc*WORD_TRYTES*24;
        sp=(sp/WORD_TRYTES)*WORD_TRYTES;
        for(int i=0;i<gargc;i++){
            size_t sl=strlen(gargv[i]);
            int per=argv8?2:1;
            __int128_t need=(((__int128_t)sl*per+1+WORD_TRYTES-1)/WORD_TRYTES)*WORD_TRYTES;   /* 串+NUL，word 对齐 */
            if(sp-need<4096) break;             /* 安全下界：不碰代码/栈区 */
            __int128_t sentry=sp-need;          /* 先减后写：串占 [sentry,sp)，互不重叠 */
            store_word_nl(v,arr+(__int128_t)i*WORD_TRYTES,(__uint128_t)sentry);
            for(size_t k=0;k<sl;k++){
                uint8_t c=(uint8_t)(gargv[i][k]%243);
                if(argv8){
                    v->mem_ref[sentry+2*k]=c;
                    v->mem_ref[sentry+2*k+1]=(uint8_t)((gargv[i][k]/243)%3);
                } else
                    v->mem_ref[sentry+k]=c;
            }
            v->mem_ref[sentry+sl*per]=0;
            if(argv8) v->mem_ref[sentry+sl*per+1]=0;
            sp=sentry;
        }
        store_word_nl(v,arr+(__int128_t)gargc*WORD_TRYTES,0);    /* argv[argc]=NULL */
    } else {
        /* 无 guest 参数：完全不动内存（零页可能被数据段占用，
         * wasm hello 的 data 段从 0 起，写零会把段数据清掉）。 */
    }
}
static void vm_init(VM *v,Inst *prog,int n,uint8_t *segmem,uint8_t *stdin_data,size_t stdin_len){
    vm_init_ex(v,prog,n,segmem,stdin_data,stdin_len,NULL,NULL,0,NULL);
}

/* ---------------- CLI ---------------- */
static const CvmTargetSpec *cvm_find_target(const char *name){
    if(!name) return NULL;
    for(size_t i=0;i<CVM_TARGET_COUNT;i++){
        if(!strcmp(CVM_TARGETS[i].id,name)||!strcmp(CVM_TARGETS[i].name,name)) return &CVM_TARGETS[i];
    }
    return NULL;
}
static int cvm_select_target(const char *name){
    const CvmTargetSpec *t=cvm_find_target(name);
    if(!t){
        fprintf(stderr,"CVM: 未知目标 %s。已知目标：",name?name:"(null)");
        for(size_t i=0;i<CVM_TARGET_COUNT;i++) fprintf(stderr,"%s%s(%s)",i?", ":"",CVM_TARGETS[i].id,CVM_TARGETS[i].name);
        fprintf(stderr,"\n");
        return 1;
    }
    if(!t->vm_available||t->xlen_trit!=XLEN||t->word_trytes!=CVM_DEFAULT_WORD_TRYTES||t->nreg!=NREG){
        fprintf(stderr,"CVM: 目标 %s（%s）尚未实现：当前 CVM 仅有 TriRV40G 蓝本（XLEN=%d/word=%d tryte/NREG=%d）；"
                "该目标 xlen=%d word=%d tryte nreg=%d status=%s。\n",
                t->id,t->name,XLEN,WORD_TRYTES,NREG,t->xlen_trit,t->word_trytes,t->nreg,t->status);
        return 2;
    }
    return 0;
}
static void usage(const char *p){fprintf(stderr,"用法: %s [--target id|规范名] [-n 次数] [-t 线程数] [-m 步数] [-s] [-o 地址] <prog.trv> [stdin文件] [-- guest参数...]\n"
    "  --target  Profile 目标（默认 %s；当前仅 TriRV40G 可执行）\n"
    "  -s  共享内存 SMP 模式：所有实例共享同一内存与原子锁\n"
    "  -a  AMP 模式：N 实例各持私有内存 + mailbox/共享窗，单步轮转调度\n"
    "  -m  最大执行步数（默认 120000000；40-trit guest limb 2^16 重校，原 50M）\n"
    "  -o  运行后把该 tryte 地址的 8-tryte word 以 8 字节写到 stdout\n"
    "  --  之后的参数作为 guest 程序的 argv（argv[0]=.trv 路径）\n",p,CVM_DEFAULT_TARGET);}
static void trv_tele_dump(VM *v, long total_steps)
{
    const char *tp;
    FILE *tf;
    long long base, fin, peak;
    int pi;
    if(!trv_tele_on) return;
    tp = getenv("TRV_VM_TELEMETRY");
    if(!tp || !tp[0]) return;
    tf = fopen(tp, "w");
    if(!tf) return;
    base = (long long)v->heap_base;
    fin = (long long)v->brk_ptr;
    peak = trv_tele_peak;
    if(peak < base) peak = base;
    if(peak < fin) peak = fin;
    fprintf(tf, "base %lld\npeak %lld\nfinal %lld\nsteps %ld\nhalted %d\nexit %lld\n",
            base, peak, fin, total_steps, v->halted, (long long)v->exit_code);
    for(pi = 0; pi < 3; pi++)
        if(trv_tele_seen[pi]) fprintf(tf, "phase%d %lld\n", pi + 1, trv_tele_phase[pi]);
    fclose(tf);
}
int main(int argc,char**argv){
#ifdef TRV_AUDIT_CANONICAL
    { const char *ae = getenv("TRV_AUDIT_CANONICAL"); g_audit_canonical = ae && *ae && *ae != '0'; }
#endif
    init_consts();init_trit_tab();dbg_init();snap_init_env();
    { const char *tp0 = getenv("TRV_VM_TELEMETRY"); trv_tele_on = (tp0 && tp0[0]) ? 1 : 0; }
    int repeat=1,nthreads=0,argi=1,shared=0,amp_mode=0,outaddr=-1;
    long max_steps=120000000;
    const char *target=CVM_DEFAULT_TARGET;
    while(argi<argc&&argv[argi][0]=='-'){
        if(!strcmp(argv[argi],"--target")){
            if(argi+1>=argc){fprintf(stderr,"--target 需要参数\n");return 1;}
            target=argv[++argi];argi++;
        }
        else if(!strncmp(argv[argi],"--target=",9)){target=argv[argi]+9;argi++;}
        else if(!strcmp(argv[argi],"-n")){repeat=atoi(argv[++argi]);argi++;
            if(repeat<1){fprintf(stderr,"-n 必须 ≥1\n");return 1;}}
        else if(!strcmp(argv[argi],"-m")){max_steps=atol(argv[++argi]);argi++;
            if(max_steps<1){fprintf(stderr,"-m 必须 ≥1\n");return 1;}}
        else if(!strcmp(argv[argi],"-t")){nthreads=atoi(argv[++argi]);argi++;
            if(nthreads<0){fprintf(stderr,"-t 必须 ≥0\n");return 1;}}
        else if(!strcmp(argv[argi],"-s")){shared=1;argi++;}
        else if(!strcmp(argv[argi],"-a")){amp_mode=1;repeat=atoi(argv[++argi]);argi++;
            if(repeat<1){fprintf(stderr,"-a 必须 ≥1\n");return 1;}
            if(repeat>AMP_MAX_CORES){fprintf(stderr,"AMP 实例上限 %d\n",AMP_MAX_CORES);return 1;}}
        else if(!strcmp(argv[argi],"-o")){outaddr=atoi(argv[++argi]);argi++;
            if(outaddr<0){fprintf(stderr,"-o 必须 ≥0\n");return 1;}}
        else break;
    }
    { int trc=cvm_select_target(target); if(trc) return trc; }
    if(argi>=argc){usage(argv[0]);return 1;}
    uint8_t *segmem=calloc(1,MEMSZ);
    Inst *prog=NULL;int nprog=0;
    int *offs=NULL;
    if(load_trv(argv[argi],&prog,&nprog,segmem,&offs))return 1;
    argi++;
    /* guest 命令行参数：
     *   prog [stdin文件] -- guest参数...   （-- 前的下一个参数若不是 --，
     *   仍按旧行为当 stdin 文件——全部既有测试脚本不受影响）
     * gargv[0]=程序路径（.trv），其余依序映射 guest argv。 */
    char **gargv=NULL;int gargc=0;
    uint8_t *stdin_data=NULL;size_t stdin_len=0;
    {   /* 先认 stdin 文件：从 argi 起到 "--" 之前的非选项参数 */
        int stop=argi;
        while(stop<argc&&strcmp(argv[stop],"--")) stop++;
        if(argi<stop){                      /* [argi, stop) 有 stdin 文件候选 */
            if(!strcmp(argv[argi],"-")){    /* "-" = 宿主 stdin 管道（unix 惯例） */
                size_t cap=1<<16;stdin_data=malloc(cap);size_t got=0;
                if(stdin_data){
                    size_t r;
                    while((r=fread(stdin_data+got,1,cap-got,stdin))>0){got+=r;if(got==cap){cap*=2;stdin_data=realloc(stdin_data,cap);}}
                    stdin_len=got;
                }
            } else {
                FILE *sf=fopen(argv[argi],"rb");
                if(sf){fseek(sf,0,SEEK_END);stdin_len=ftell(sf);rewind(sf);stdin_data=malloc(stdin_len?stdin_len:1);fread(stdin_data,1,stdin_len,sf);fclose(sf);}
            }
        }
        if(stop<argc){                      /* 有 "--"：其后全部为 guest argv */
            argi=stop+1;
            gargc=argc-argi+1;
            gargv=malloc(sizeof(char*)*(size_t)gargc);
            gargv[0]=argv[argi-2];          /* argv[0] = 程序路径（.trv） */
            for(int i=1;i<gargc;i++) gargv[i]=argv[argi-1+i];
        }
    }
    /* SMP 模式：所有实例共享一段公共内存 + 一把原子锁。
     * 关键：初始内存镜像只能加载一次——若每核都 memcpy 会在串行/并行下反复清零共享计数器。 */
    uint8_t *shared_mem=shared?calloc(1,MEMSZ):NULL;
    if(shared) memcpy(shared_mem,segmem,MEMSZ);   /* 共享镜像：初始化一次 */
    SharedSync sync={0,0};
    if (g_resume_path) {
        if (shared || amp_mode || repeat != 1) {
            fprintf(stderr, "[snapshot] resume requires single non-shared VM\n");
            return 1;
        }
        repeat = 1;
    }
    VM *vms=calloc(1,sizeof(VM)*(size_t)repeat);
    {
#ifdef TRV_PROFILE
        const char *pon = getenv("TRV_PROFILE");
        const char *psamp = getenv("TRV_PROFILE_SAMPLE");
        unsigned nsamp = psamp ? (unsigned)strtoul(psamp, NULL, 10) : 16;
        if (pon && !strcmp(pon, "0")) trv_prof_on = 0;
        if (nsamp < 1) nsamp = 1;
        if ((nsamp & (nsamp - 1)) != 0) nsamp = 16;   /* 只接受 2 的幂 */
        trv_prof_mask = nsamp - 1;
#endif
        const char *psec = getenv("TRV_PROGRESS_SEC");
        if (psec && atoi(psec) > 0) {
            struct sigaction sa;
            g_progress_sec = atoi(psec);
            g_progress_vm = &vms[0];
            memset(&sa, 0, sizeof sa);
            sa.sa_handler = progress_handler;
            sigemptyset(&sa.sa_mask);
            sa.sa_flags = SA_RESTART;
            sigaction(SIGALRM, &sa, NULL);
            alarm((unsigned)g_progress_sec);
        }
    }
    struct timespec t0,t1;clock_gettime(CLOCK_MONOTONIC,&t0);
    if(amp_mode){
        /* T11 AMP：各核私有内存（同镜像），mailbox+共享窗协作轮转。
         * 单步轮转 + 步间窗口同步 = 顺序一致性（与 PyVM run_amp 同构，
         * 契约测试可复现）；真硬件并行窗口属 B3 SMP 范畴。 */
        if(repeat>AMP_MAX_CORES){fprintf(stderr,"AMP 实例上限 %d\n",AMP_MAX_CORES);return 1;}
        AmpHub hub;memset(&hub,0,sizeof(hub));hub.ncores=repeat;
        for(int r=0;r<repeat;r++){
            vm_init_ex(&vms[r],prog,nprog,segmem,stdin_data,stdin_len,NULL,&sync,gargc,gargv);
            vms[r].core_id=r; vms[r].amp=&hub;
            vm_attach_offs(&vms[r],offs,nprog);
            hub.cores[r]=&vms[r];
        }
        long amp_steps=0;
        while(1){
            int alive=0,runnable=0;
            for(int r=0;r<repeat;r++){
                if(!vms[r].halted){alive=1;if(!hub.blocked[r])runnable=1;}
            }
            if(!alive) break;
            if(!runnable){          /* ADR-23①：全体存活核挂 mrecvw = 死锁，诚实停机 */
                hub.deadlocked=1;
                for(int r=0;r<repeat;r++) if(!vms[r].halted) vms[r].halted=1;
                break;
            }
            for(int r=0;r<repeat;r++){
                if(vms[r].halted||hub.blocked[r]) continue;
                step(&vms[r]);      /* 单步切片（vm_run(v,1) 的 max 是总额度——首次后恒 0 步死锁实证） */
                for(int j=0;j<repeat;j++){
                    if(j==r) continue;
                    memcpy(vms[j].mem_ref+AMP_SHARED_BASE,
                           vms[r].mem_ref+AMP_SHARED_BASE,AMP_SHARED_SZ);
                }
                memcpy(hub.shared,vms[r].mem_ref+AMP_SHARED_BASE,AMP_SHARED_SZ);
                amp_steps++;
                if(amp_steps>=200000000){break;}
            }
        }
        if(getenv("TRV_AMP_DEBUG"))fprintf(stderr,"[amp] steps=%ld exits=",amp_steps);
        for(int r=0;r<repeat;r++)if(getenv("TRV_AMP_DEBUG"))fprintf(stderr,"%d ",vms[r].exit_code);
        if(getenv("TRV_AMP_DEBUG"))fprintf(stderr,"\n");
    } else
    #pragma omp parallel for num_threads(nthreads?nthreads:1) if(repeat>1)
    for(int r=0;r<repeat;r++){
        vm_init_ex(&vms[r],prog,nprog,shared_mem?shared_mem:segmem,stdin_data,stdin_len,shared_mem,&sync,gargc,gargv);
        vm_attach_offs(&vms[r],offs,nprog);
        if (r == 0 && g_resume_path) {
            if (snap_load(&vms[r], g_resume_path) != 0) {
                vms[r].halted = 1;
                vms[r].exit_code = 1;
            }
            if (max_steps <= vms[r].steps) {
                fprintf(stderr, "[snapshot] extending max_steps from %ld to %ld\n",
                        max_steps, vms[r].steps + 1000000000L);
                max_steps = vms[r].steps + 1000000000L;
            }
        }
#ifdef TRIRV_SWITCH
        vm_run(&vms[r],max_steps);
#else
        vm_run_cg(&vms[r],max_steps);
#endif
    }
    clock_gettime(CLOCK_MONOTONIC,&t1);
    double sec=(t1.tv_sec-t0.tv_sec)+(t1.tv_nsec-t0.tv_nsec)/1e9;
    if(outaddr>=0 && outaddr+WORD_TRYTES<=MEMSZ){
        uint8_t *base=shared_mem?shared_mem:vms[0].mem_ref;
        for(int i=0;i<WORD_TRYTES;i++) fwrite(&base[outaddr+i],1,1,stdout);  /* word trytes */
    } else fwrite(vms[0].output,1,vms[0].out_len,stdout);
    long total_steps=0;for(int r=0;r<repeat;r++)total_steps+=vms[r].steps;
    fprintf(stderr,"\n[TriRV C VM] 实例=%d 指令=%d 步数=%ld 时间=%.4fs 吞吐=%.2f MIPS exit=%lld halted=%d shared=%d pc=%d\n",
            repeat,nprog,total_steps,sec,sec>0?total_steps/sec/1e6:0,(long long)vms[0].exit_code,vms[0].halted,shared,vms[0].pc_);
    trv_tele_dump(&vms[0], total_steps);
#ifdef TRV_PROFILE
    trv_prof_dump(total_steps);
#endif
    if(!vms[0].halted){
        fprintf(stderr,"[TriRV] 警告: 步数耗尽未停机（halted=0）——死循环或步数不足\n");
        /* 未停机 ≠ 成功：返回 124（timeout 惯例）。曾返回 exit_code（通常 0），
           调用方/门禁会把死循环误判为通过（stage2 步数耗尽实证）。 */
        if(amp_mode) return 124;
        return 124;
    }
    if(amp_mode) return 0;    /* AMP 多实例：不传播（各核独立退出码在 stderr） */
    return (int)(vms[0].exit_code & 0xFF);
}
