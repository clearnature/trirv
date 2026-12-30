#include <stdlib.h>
#include <time.h>
#include <setjmp.h>
#include <semaphore.h>
/* guest_math.c —— binary_c profile 的 guest libm 子集。
 * 覆盖 TCC 自编译实际使用的 ldexpl/floorl/powl/logl/fabsl/isnan/isinf/signbit。
 * 浮点存储是 TriRV TF40；整数转换走 FCVT（整数位精确）。 */
long double fabsl(long double x)
{
    return x < 0.0L ? -x : x;
}

int isnan(long double x)
{
    return x != x;
}

int isinf(long double x)
{
    if (x != x)
        return 0;
    return x > 1.0e300L || x < -1.0e300L;
}

int signbit(long double x)
{
    return x < 0.0L;
}

long double ldexpl(long double x, int e)
{
    while (e > 0) {
        x *= 2.0L;
        e--;
    }
    while (e < 0) {
        x /= 2.0L;
        e++;
    }
    return x;
}

long double floorl(long double x)
{
    long long n = (long long)x;
    long double y = (long double)n;
    if (y > x)
        y -= 1.0L;
    return y;
}

long double powl(long double x, long double y)
{
    long long n = (long long)y;
    long double b = x, r = 1.0L;
    int neg = n < 0;
    if (neg)
        n = -n;
    while (n > 0) {
        if (n % 2)
            r *= b;
        b *= b;
        n /= 2;
    }
    return neg ? 1.0L / r : r;
}

long double logl(long double x)
{
    int e = 0;
    long double z, z2, term, sum, ii;
    int i;
    if (x <= 0.0L)
        return 0.0L;
    while (x >= 3.0L) {
        x /= 3.0L;
        e++;
    }
    while (x < 1.0L) {
        x *= 3.0L;
        e--;
    }
    z = (x - 1.0L) / (x + 1.0L);
    z2 = z * z;
    term = z;
    sum = 0.0L;
    ii = 1.0L;
    for (i = 0; i < 40; i++) {
        sum += term / ii;
        term *= z2;
        ii += 2.0L;
    }
    return 2.0L * sum
         + (long double)e * 1.0986122886681096913952452369225257046475L;
}

/* unsigned long long → 浮点：拆 2^32 高低半，避免编译器再次调用
 * __floatundixf（libtcc1 实现同样会递归触发）。
 * DEF-SHL-01（2026-12-09）：不能写 a>>32 / a&0xffffffff——TriRV 的 >> 是 ÷3^k、
 * & 是逐 trit；guest 上用 / 4294967296ULL 与 % 4294967296ULL（进制无关）。 */
long double __floatundixf(unsigned long long a)
{
    long long hi = (long long)(a / 4294967296ULL);
    long long lo = (long long)(a % 4294967296ULL);
    return (long double)hi * 4294967296.0L + (long double)lo;
}

double __floatundidf(unsigned long long a)
{
    long long hi = (long long)(a / 4294967296ULL);
    long long lo = (long long)(a % 4294967296ULL);
    return (double)hi * 4294967296.0 + (double)lo;
}

float __floatundisf(unsigned long long a)
{
    long long hi = (long long)(a / 4294967296ULL);
    long long lo = (long long)(a % 4294967296ULL);
    return (float)hi * 4294967296.0f + (float)lo;
}

/* ---- 浮点字符串解析（TCC 词法器用） ---- */
static int tri_isdigit(int c) { return c >= '0' && c <= '9'; }
static int tri_isspace(int c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r'
        || c == '\f' || c == '\v';
}
static int tri_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

long double strtold(const char *s, char **end)
{
    const char *p = s;
    int neg = 0, exp = 0, eneg = 0, any = 0;
    long double v = 0.0L, scale = 1.0L;

    while (tri_isspace((unsigned char)*p))
        p++;
    if (*p == '+' || *p == '-') {
        neg = (*p == '-');
        p++;
    }
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        int d;
        p += 2;
        while ((d = tri_hexval((unsigned char)*p)) >= 0) {
            v = v * 16.0L + (long double)d;
            p++;
            any = 1;
        }
        if (*p == '.') {
            p++;
            while ((d = tri_hexval((unsigned char)*p)) >= 0) {
                scale *= 16.0L;
                v += (long double)d / scale;
                p++;
                any = 1;
            }
        }
        if (*p == 'p' || *p == 'P') {
            p++;
            if (*p == '+' || *p == '-') {
                eneg = (*p == '-');
                p++;
            }
            while (tri_isdigit((unsigned char)*p)) {
                exp = exp * 10 + (*p - '0');
                p++;
            }
            if (eneg)
                exp = -exp;
            while (exp > 0) { v *= 2.0L; exp--; }
            while (exp < 0) { v /= 2.0L; exp++; }
        }
    } else {
        while (tri_isdigit((unsigned char)*p)) {
            v = v * 10.0L + (long double)(*p - '0');
            p++;
            any = 1;
        }
        if (*p == '.') {
            p++;
            while (tri_isdigit((unsigned char)*p)) {
                scale *= 10.0L;
                v += (long double)(*p - '0') / scale;
                p++;
                any = 1;
            }
        }
        if (*p == 'e' || *p == 'E') {
            const char *q = p + 1;
            if (*q == '+' || *q == '-')
                q++;
            if (tri_isdigit((unsigned char)*q)) {
                p = q;
                eneg = (q[-1] == '-');
                while (tri_isdigit((unsigned char)*p)) {
                    exp = exp * 10 + (*p - '0');
                    p++;
                }
                if (eneg)
                    exp = -exp;
                while (exp > 0) { v *= 10.0L; exp--; }
                while (exp < 0) { v /= 10.0L; exp++; }
            }
        }
    }
    if (end)
        *end = (char *)(any ? p : s);
    return neg ? -v : v;
}

double strtod(const char *s, char **end) { return (double)strtold(s, end); }
float strtof(const char *s, char **end) { return (float)strtold(s, end); }
double atof(const char *s) { return (double)strtold(s, 0); }


/* ---- 时间：自举期用确定性 0（1970-01-01 UTC） ---- */
time_t time(time_t *p)
{
    if (p)
        *p = 0;
    return 0;
}

struct tm *localtime(const time_t *t)
{
    static struct tm x;
    (void)t;
    x.tm_sec = 0; x.tm_min = 0; x.tm_hour = 0;
    x.tm_mday = 1; x.tm_mon = 0; x.tm_year = 70;
    x.tm_wday = 4; x.tm_yday = 0; x.tm_isdst = 0;
    return &x;
}


/* ---- qsort：插入排序 + 邻接搬移（自举只用指针数组，size<=256） ---- */
static unsigned char tri_qsort_tmp[256];
void qsort(void *base, int n, int size, int (*cmp)(const void *, const void *))
{
    char *a = base;
    int i, j, k;
    if (n < 2 || size <= 0 || size > 256)
        return;
    for (i = 1; i < n; i++) {
        for (k = 0; k < size; k++)
            tri_qsort_tmp[k] = (unsigned char)a[i * size + k];
        j = i;
        while (j > 0 && cmp((void *)(a + (j - 1) * size),
                            (void *)tri_qsort_tmp) > 0) {
            for (k = 0; k < size; k++)
                a[j * size + k] = a[(j - 1) * size + k];
            j--;
        }
        for (k = 0; k < size; k++)
            a[j * size + k] = (char)tri_qsort_tmp[k];
    }
}

/* ---- 整数解析 ---- */
static int tri_digit_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

unsigned long strtoul(const char *s, char **end, int base)
{
    const char *p = s;
    unsigned long v = 0;
    int neg = 0, d, any = 0;
    while (tri_isspace((unsigned char)*p)) p++;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    if ((base == 0 || base == 16) && p[0] == '0'
        && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    } else if (base == 0) {
        base = (p[0] == '0') ? 8 : 10;
    }
    for (;;) {
        d = tri_digit_val((unsigned char)*p);
        if (d >= base) break;
        v = v * (unsigned long)base + (unsigned long)d;
        p++;
        any = 1;
    }
    if (end) *end = (char *)(any ? p : s);
    return neg ? (unsigned long)0 - v : v;
}

long strtol(const char *s, char **end, int base)
{
    unsigned long v = strtoul(s, end, base);
    return (long)v;
}

/* ---- setjmp/longjmp ----
 * setjmp 在 <setjmp.h> 中定义为调用点 syscall 宏（5100），保存调用者
 * 寄存器/PC；longjmp 函数恢复上下文（5101），不返回。 */
extern long __tri_syscall(long n, long a0, long a1, long a2, long a3, long a4, long a5);
void longjmp(jmp_buf b, int v)
{
    __tri_syscall(5101, (long)b, v, 0, 0, 0, 0);
    exit(2);                           /* VM 不应返回；防御 */
}

/* ---- 字符集查找 ---- */
char *strpbrk(const char *s, const char *accept)
{
    int i, j;
    for (i = 0; s[i]; i++)
        for (j = 0; accept[j]; j++)
            if (s[i] == accept[j])
                return (char *)(s + i);
    return 0;
}

int strspn(const char *s, const char *accept)
{
    int i, j, ok;
    for (i = 0; s[i]; i++) {
        ok = 0;
        for (j = 0; accept[j]; j++)
            if (s[i] == accept[j]) { ok = 1; break; }
        if (!ok) break;
    }
    return i;
}

int strcspn(const char *s, const char *reject)
{
    int i, j;
    for (i = 0; s[i]; i++)
        for (j = 0; reject[j]; j++)
            if (s[i] == reject[j])
                return i;
    return i;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    return (unsigned long long)strtoul(s, end, base);
}

long long strtoll(const char *s, char **end, int base)
{
    return (long long)strtol(s, end, base);
}

/* ---- 信号量：自举单线程 no-op（TCC 的 TCCSem 包装） ---- */
int sem_init(sem_t *sem, int pshared, unsigned value)
{
    (void)pshared;
    if (sem) sem->value = (int)value;
    return 0;
}
int sem_wait(sem_t *sem) { (void)sem; return 0; }
int sem_post(sem_t *sem) { (void)sem; return 0; }
int sem_destroy(sem_t *sem) { (void)sem; return 0; }

unsigned long long __fixunsxfdi(long double a)
{
    if (a < 0.0L)
        return 0;
    return (unsigned long long)(long long)a;
}

/* S2：double → unsigned long long（seed 编译器 opt-out 后浮点转换走原生
 * 路径触发的 libtcc1 缺口）。负值截 0（同 __fixunsxfdi 契约）；上限按
 * 63 位承载口径（2^63−1 < 3^40−1）损耗登记。 */
unsigned long long __fixunsdfdi(double a)
{
    if (a < 0.0)
        return 0;
    return (unsigned long long)(long long)a;
}
