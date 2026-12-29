/* ec_core_tri —— ecvt/fcvt/gcvt 共享核心（T9 拆分：三个薄单元经 TRVO
 * 导入本单元，同链可组合——同名强符号去重约束解除）。
 * 原单体文件头注释（上游差异/走位不变式/窗口纪律）全文移此，见 git 历史
 * 与 ecvt.c 引用。 */

int g_ec_w[6];        /* 主累加器 A */
int g_ec_buf[17];     /* ecvt 数字串（'0'..'9'）；musl n=16 规则下 g_ec_buf[16]=0 需第 17 格 */
char g_ec_zeros[16];  /* fcvt 静态零串 15 个 '0' + NUL（char 数组：返回 char* 算术，绕开 int*+cast 编译坑） */
int g_ec_tmp[6];
int g_ec_w3[6];

int SD_E_BASE = 10000000000000000;     /* 10^16 */
/* 3^39 级常量运行时化（ADR-01 v2 TF40：符号权重 3^39；同 strtod_tri 坑：字面量 > uint64 前端截断）。
   契约：消费前必调 ec_big_init()。 */
int SD_E_P10 = 59049;                  /* 3^10（P39 合成因子） */
int SD_E_P29 = 68630377364883;         /* 3^29（TF40 尾数字段容量） */
int SD_E_P39 = 0;                      /* 3^39 = SD_E_P29*SD_E_P10（运行时合成，符号权重） */
int SD_E_P2M39 = 0;                    /* 2×3^39 = 3^40-3^39（运行时合成，负 raw 归一） */
int SD_E_BIG_INIT = 0;

void ec_big_init(void)
{
    if (SD_E_BIG_INIT) return;
    SD_E_P39 = SD_E_P29 * SD_E_P10;
    SD_E_P2M39 = SD_E_P39 + SD_E_P39;
    SD_E_BIG_INIT = 1;
}

int ec_isroom(int *w)
{
    return w[5] == 0;                  /* A < 10^80 */
}

int ec_mul(int *w, int f)
{
    int c = 0;
    int i = 0;
    while (i < 6) {
        int cur = w[i] * f + c;
        w[i] = cur - cur / SD_E_BASE * SD_E_BASE;
        c = cur / SD_E_BASE;
        i = i + 1;
    }
    return c;
}

int ec_div(int *w, int d)
{
    int r = 0;
    int i = 5;
    while (i >= 0) {
        int cur = r * SD_E_BASE + w[i];
        w[i] = cur / d;
        r = cur - cur / d * d;
        i = i - 1;
    }
    return r;
}

void ec_copy(int *d, int *s)
{
    int i = 0;
    while (i < 6) { d[i] = s[i]; i = i + 1; }
}

void ec_setw(int *w, int lo, int hi)
{
    int i = 2;
    w[0] = lo;
    w[1] = hi;
    while (i < 6) { w[i] = 0; i = i + 1; }
}

void ec_init_zeros(void)
{
    int i = 0;
    while (i < 15) { g_ec_zeros[i] = 48; i = i + 1; }
    g_ec_zeros[15] = 0;                            /* NUL 终止：切片 write 全长可解析 */
}
/* 注：g_ec_zeros 用 char 数组——int* 算术 + (char*) cast 的返回在
   trirv_cc 上实测返回 0（编译坑），char* + int 直返正常。 */

/* ---- ecvt 核心：raw → n 位十进制数字 + decpt + sign ----
 * 返回 g_ec_buf（长度 n 的数字串，无 NUL——POSIX ecvt 不带终止符，
 * 但 TriRV 加收尾 0 便于 guest 使用，buf 容量 16 > 15 上限）。 */
int *ec_core(int raw, int n, int *decpt, int *sign)
{
    int s = 0;
    int rest;
    int E;
    int M;
    int f;
    int g = 0;
    int sticky = 0;
    int i;
    int carry;
    int tail_ge_half;
    int d;

    /* s=1 的 raw（mod 3^40 ≥ 3^39，TF40 符号权重）在平衡解读下可能为负：
       raw < 0 ⟺ mod 过半（负半轴），先 +2×3^39 归一回 [3^39, 3^40) 再拆符号 */
    if (raw < 0) { s = 1; raw = raw + SD_E_P2M39; }
    else if (raw >= SD_E_P39) { s = 1; raw = raw - SD_E_P39; }
    E = raw / SD_E_P29;
    M = raw - E * SD_E_P29;
    *sign = s;

    if (n < 1 || n > 16) n = 15;
    g_ec_buf[n] = 0;

    /* 特殊值：±Inf / NaN（TriRV 定义） */
    if (E >= 59048) {
        i = 0;
        while (i < n) { g_ec_buf[i] = 48; i = i + 1; }
        *decpt = 0;
        return g_ec_buf;
    }
    if (E == 0 && M == 0) {
        i = 0;
        while (i < n) { g_ec_buf[i] = 48; i = i + 1; }
        *decpt = 1;
        return g_ec_buf;
    }

    /* A = M（6 字分解；M ∈ [3^28, 3^29)，TF40 归一化窗） */
    ec_setw(g_ec_w, 0, 0);
    g_ec_w[0] = M - M / SD_E_BASE * SD_E_BASE;
    g_ec_w[1] = M / SD_E_BASE;

    /* 吸收 f = (E-bias) - 28 到 A——格式值 = (M/3^28)×3^(E-bias)，
       M 是整数字段，3^28 分母必须一并走位 */
    f = E - 29524 - 28;
    while (f != 0) {
        if (f > 0) {
            if (ec_isroom(g_ec_w)) { ec_mul(g_ec_w, 3); f = f - 1; }
            else { if (ec_div(g_ec_w, 10) != 0) sticky = 1; g = g - 1; }
        } else {
            /* ÷3 门槛 10^60：低于则先 ×10 抬升（×10 精确） */
            if (g_ec_w[3] != 0 || g_ec_w[4] != 0 || g_ec_w[5] != 0) {
                if (ec_div(g_ec_w, 3) != 0) sticky = 1;
                f = f + 1;
            } else {
                ec_mul(g_ec_w, 10);
                g = g + 1;
            }
        }
    }
    /* 终态 V = A/10^g；归一到 [10^44, 10^45)
       A ≥ 10^45 ⟺ w[2] ≥ 10^13 或高位非零；A < 10^44 ⟺ w[2] < 10^12 且高位零 */
    while (g_ec_w[2] >= 10000000000000 || g_ec_w[3] != 0 || g_ec_w[4] != 0 || g_ec_w[5] != 0) {
        if (ec_div(g_ec_w, 10) != 0) sticky = 1;
        g = g - 1;
    }
    while (g_ec_w[2] < 1000000000000 && g_ec_w[3] == 0 && g_ec_w[4] == 0 && g_ec_w[5] == 0) {
        ec_mul(g_ec_w, 10);
        g = g + 1;
    }
    *decpt = 45 - g;

    /* 逐位提取 */
    i = 0;
    while (i < n) {
        ec_mul(g_ec_w, 10);                       /* A ∈ [10^45, 10^46) 或更小 */
        d = g_ec_w[2] / 10000000000000;           /* ÷10^13 → [0,10) */
        g_ec_w[2] = g_ec_w[2] - d * 10000000000000;
        g_ec_buf[i] = 48 + d;
        i = i + 1;
    }
    /* 舍入：tail = A；up iff 2·tail ≥ 10^45（tie → sticky 半升） */
    tail_ge_half = 0;
    if (g_ec_w[2] > 5000000000000) tail_ge_half = 1;
    else if (g_ec_w[2] == 5000000000000) {
        if (g_ec_w[1] != 0 || g_ec_w[0] != 0) tail_ge_half = 1;
        else tail_ge_half = 1;                      /* 精确 tie：half-up（对齐 trirv_float 2r>=den） */
    } else if (sticky != 0 && g_ec_w[2] == 4999999999999 &&
               g_ec_w[1] == 9999999999999999 && g_ec_w[0] == 9999999999999999) {
        /* tail = mid-1 且走位有损（sticky）：真值在 mid 或 mid+δ（δ<1 单位）
           ——十进制 .5 精确 tie 被 ÷3/÷10 的 <1 单位损耗压到 mid-1，
           按真值 half-up 应升格。亚单位歧义带记账于 ecvt.c 文件头。 */
        tail_ge_half = 1;
    }
    if (tail_ge_half != 0) {
        carry = 1;
        i = n - 1;
        while (carry != 0 && i >= 0) {
            g_ec_buf[i] = g_ec_buf[i] + 1;
            if (g_ec_buf[i] == 58) { g_ec_buf[i] = 48; i = i - 1; }
            else carry = 0;
        }
        if (carry != 0) {
            /* 全 9 进位：右移一位，首位 '1'，decpt+1 */
            i = n - 1;
            while (i > 0) { g_ec_buf[i] = g_ec_buf[i - 1]; i = i - 1; }
            g_ec_buf[0] = 49;
            *decpt = *decpt + 1;
        }
    }
    return g_ec_buf;
}

/* 找 |x| 的 decpt（不产出数字串）：用于 fcvt 的 lz 判定。
   直接调 ec_core 一次拿 decpt（n 用最小 1）。 */
int ec_peek_decpt(int raw, int *sign)
{
    int d = 0;
    ec_core(raw, 1, &d, sign);
    return d;
}

/* 注：g_ec_zeros 用 char 数组——int* 算术 + (char*) cast 的返回在
   trirv_cc 上实测返回 0（编译坑），char* + int 直返正常。 */

int *ec_dbg_zeros(void) { return g_ec_zeros; }

int *ec_dbg_zp(void) { return g_ec_zeros + 12; }
