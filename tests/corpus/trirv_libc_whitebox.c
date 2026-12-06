/* trirv_libc_whitebox.c — guest 分配器白盒：realloc 原地扩张 / 收缩 + 尺寸算术的溢出检查。
 *
 * 四列同源：宿主 gcc/clang（套件做测试本地的词法适配）、trirv_cc、tri-tcc、trirv_cc 经
 * trirv_cc_backend.compile_c → PyVM。不用 stdio：每项失败记一个三进制位
 * （WB_MASK = WB_MASK * 3 + f），最后用 write(1) 写出「WB_MASK <n>」，四列都必须是 0
 * （VM 的退出码只有 8 位视图，装不下掩码）。只用 int、unsigned 和指针。
 *
 * 期望一律按「字」写，不写死任何宿主数字：请求 n tryte 占 2 + (n + 8) / 9 个字，每字
 * 9 tryte；步长 s 在运行期由这条公式推出（wb_stride），用例里的尺寸都是 wb_bytes(字数)。
 * 宿主列是步长 8 的适配副本（long 字）：适配只改 wb_need / wb_bytes 里的步长，
 * 所以这两个函数是语料里唯一写步长字面量的地方。
 *
 * 堆的形态：wb_run 开头先做一次分配再释放，堆从此是「堆底一块空闲区、铺到堆顶」。
 * 每个分配型用例开头用 wb_pad 把这一块整个占掉——之后每块都从堆顶分配、彼此相邻，
 * 用例里的地址期望才成立；结束时连填充块一起释放，堆回到原形态。t00 核对起点，
 * t15 核对收尾。 */
int write(int fd, void *buf, unsigned n);   /* libc 的诊断路径用到 write/exit 而自己不带原型 */
void exit(int status);
#include "trirv_libc.c"

static int WB_MASK;               /* 三进制失败掩码：逐项 mask = mask * 3 + f，先调用的用例在高位 */
static int WB_BASE;               /* main 开头的堆顶；此时堆里没有任何块，即堆底 */
static int WB_R;                  /* 伪随机序列的状态（纯算术，四列同一序列） */

/* 与分配器同一公式：请求 n tryte 占多少个字（含 2 字块头） */
static int wb_need(int n)
{
    return 2 + (n + 8) / 9;
}

/* words 个字的请求量（数据 words - 2 字）：wb_need(wb_bytes(w)) == w */
static int wb_bytes(int words)
{
    return (words - 2) * 9;
}

/* 步长（每字多少 tryte）：wb_need(s + 1) 是第一个占 4 字的请求 */
static int wb_stride(void)
{
    int s;
    s = 1;
    while (wb_need(s + 1) == 3) s = s + 1;
    return s;
}

static void wb(int f)
{
    WB_MASK = WB_MASK * 3 + (f ? 1 : 0);
}

static int *wb_top(void)
{
    int *t;
    t = (int *)brk(0);
    return t;
}

static int *wb_base(void)
{
    int *b;
    b = (int *)WB_BASE;
    return b;
}

static int *wb_head(void)
{
    int *h;
    h = TRI_FREE_HEAD;
    return h;
}

/* 把堆里那唯一的空闲块（从堆底铺到堆顶）整个占用掉；起点形态不对返回 0。用完 free 归还 */
static int *wb_pad(void)
{
    int *h; int *pad;
    h = wb_head();
    if (h != wb_base()) return 0;
    if (*(h + 1) != 0) return 0;
    if (h + *h != wb_top()) return 0;
    pad = malloc(brk(0) - WB_BASE - 2 * wb_stride());
    if (pad != h + 2) return 0;
    if (wb_head() != 0) return 0;
    return pad;
}

/* 填入印记：第 w 个字 = st + w */
static void wb_fill(int *p, int words, int st)
{
    int w;
    w = 0;
    while (w < words) {
        *(p + w) = st + w;
        w = w + 1;
    }
}

/* words 个字都等于印记才返回 0 */
static int wb_check(int *p, int words, int st)
{
    int w;
    w = 0;
    while (w < words) {
        if (*(p + w) != st + w) return 1;
        w = w + 1;
    }
    return 0;
}

/* 空闲表自检：每块至少 3 字、落在 [堆底, 堆顶) 内、按地址升序、互不相邻（相邻就该已合并）。
 * 返回 0 = 正常，否则是错误码。 */
static int wb_freelist_ok(void)
{
    int *cur; int *prev; int *top; int n;
    prev = 0;
    cur = wb_head();
    top = wb_top();
    n = 0;
    while (cur != 0) {
        if (*cur < 3) return 1;
        if (cur < wb_base()) return 2;
        if (cur + *cur > top) return 3;
        if (prev != 0) {
            if (prev + *prev > cur) return 4;
            if (prev + *prev == cur) return 5;
        }
        prev = cur;
        cur = *((int **)cur + 1);
        n = n + 1;
        if (n > 100000) return 6;
    }
    return 0;
}

/* 从堆底按块头逐块走到堆顶：块头串起来恰好铺满 [堆底, 堆顶)。返回 0 = 正常。 */
static int wb_heap_ok(void)
{
    int *b; int *top; int n;
    b = wb_base();
    top = wb_top();
    n = 0;
    while (b < top) {
        if (*b < 2) return 1;
        b = b + *b;
        n = n + 1;
        if (n > 200000) return 2;
    }
    return b == top ? 0 : 3;
}

static int wb_rnd(int m)
{
    WB_R = (WB_R * 75 + 74) % 65537;
    return WB_R % m;
}

/* 把一段以 0 结尾的文本写到标准输出 */
static void wb_puts(const char *s)
{
    int n;
    n = 0;
    while (s[n] != 0) n = n + 1;
    write(1, (void *)s, n);
}

/* 把掩码按十进制写到标准输出：「WB_MASK <n>」 */
static void wb_report(void)
{
    char buf[40];
    int n; int i; int v; char t;
    v = WB_MASK;
    n = 0;
    do { buf[n] = '0' + v % 10; v = v / 10; n = n + 1; } while (v != 0);
    i = 0;
    while (i < n / 2) { t = buf[i]; buf[i] = buf[n - 1 - i]; buf[n - 1 - i] = t; i = i + 1; }
    buf[n] = '\n';
    wb_puts("WB_MASK ");
    write(1, buf, n + 1);
}

/* t01 无符号最大值在运行期求得：加 1 回到 0，步长的最大倍数不超过它 */
static void t01(void)
{
    unsigned mx; unsigned s; int f;
    f = 0;
    s = wb_stride();
    mx = tri_umax();
    if (mx + 1 != 0) f = 1;
    if (mx / s * s > mx) f = 1;
    wb(f);
}

/* t02 tri_align9_ovf / tri_need 边界：小值逐个核对；最大可对齐值通过且值正确，再大 1 报溢出。
 * 期望的「步长的倍数」先用乘法验过（余数落在 0..s-1），不拿除法去验除法。
 * 最大可对齐值是 mx - (s-1)：n + (s-1) 恰好放得下；再大 1 就溢出。 */
static void t02(void)
{
    unsigned mx; unsigned q; unsigned o; unsigned s; int w; int f;
    f = 0;
    s = wb_stride();
    mx = tri_umax();
    q = mx / s;
    if (mx - q * s > s - 1) f = 1;
    if (tri_align9_ovf(0, &o) || o != 0) f = 1;
    if (tri_align9_ovf(1, &o) || o != s) f = 1;
    if (tri_align9_ovf(s - 1, &o) || o != s) f = 1;
    if (tri_align9_ovf(s, &o) || o != s) f = 1;
    if (tri_align9_ovf(s + 1, &o) || o != 2 * s) f = 1;
    if (tri_align9_ovf(2 * s - 1, &o) || o != 2 * s) f = 1;
    if (tri_align9_ovf(mx - (s - 1), &o) || o != q * s) f = 1;   /* 最大的可对齐值 */
    if (!tri_align9_ovf(mx - (s - 2), &o)) f = 1;               /* 再大 1：溢出 */
    if (tri_need(0, &w) || w != 2) f = 1;
    if (tri_need(1, &w) || w != 3) f = 1;
    if (tri_need(s, &w) || w != 3) f = 1;
    if (tri_need(s + 1, &w) || w != 4) f = 1;
    if (tri_need(2 * s, &w) || w != 4) f = 1;
    if (tri_need(2 * s + 1, &w) || w != 5) f = 1;
    wb(f);
}

/* t03 tri_add_ovf / tri_mul_ovf 边界：mx + 0、mx * 1、mx * 0 通过且值正确；
 * mx + 1、mx * 2 报溢出 */
static void t03(void)
{
    unsigned mx; unsigned o; int f;
    f = 0;
    mx = tri_umax();
    if (tri_add_ovf(mx, 0, &o) || o != mx) f = 1;
    if (tri_add_ovf(0, mx, &o) || o != mx) f = 1;
    if (!tri_add_ovf(mx, 1, &o)) f = 1;
    if (tri_mul_ovf(mx, 1, &o) || o != mx) f = 1;
    if (tri_mul_ovf(1, mx, &o) || o != mx) f = 1;
    if (tri_mul_ovf(mx, 0, &o) || o != 0) f = 1;
    if (!tri_mul_ovf(mx, 2, &o)) f = 1;
    if (!tri_mul_ovf(2, mx, &o)) f = 1;
    wb(f);
}

/* t04 堆顶原地扩张：指针不变、brk 恰增差额、原数据保留 */
static void t04(void)
{
    int *pad; int *p; int *q; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    p = malloc(wb_bytes(4));                 /* 堆顶 */
    p[0] = 11;
    p[1] = 22;
    b0 = brk(0);
    q = realloc(p, wb_bytes(22));            /* 贴顶 → 原地 */
    if (q != p) f = 1;
    if (brk(0) != b0 + (22 - 4) * wb_stride()) f = 1;
    if (q[0] != 11 || q[1] != 22) f = 1;
    if (*(q - 2) != 22) f = 1;
    wb_fill(q, 20, 5);
    if (wb_check(q, 20, 5)) f = 1;
    if (wb_head() != 0) f = 1;
    if (wb_heap_ok()) f = 1;
    free(q);
    free(pad);
    wb(f);
}

/* t05 吞并后继空闲块：恰好够 / 有余量（余量切回，被下一次 malloc 复用）/ 余量不足 3 字
 * 见 t05b。各用例一律写成 p = realloc(p, n)，旧指针只做相等比较——搬家语义下旧指针已失效。 */
static void t05(void)
{
    int *pad; int *a; int *b; int *c; int *d; int *old; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    a = malloc(wb_bytes(14));                /* 各 14 字，依次相邻 */
    b = malloc(wb_bytes(14));
    c = malloc(wb_bytes(14));
    a[0] = 1;
    b[0] = 2;
    c[0] = 3;
    b0 = brk(0);
    free(b);
    old = a;
    a = realloc(a, wb_bytes(28));            /* 28 字 = 14 + 14：恰好把后继吞完 */
    if (a != old) f = 1;
    if (brk(0) != b0) f = 1;
    if (a[0] != 1 || c[0] != 3) f = 1;
    if (*(a - 2) != 28) f = 1;
    if (wb_head() != 0) f = 1;
    if (wb_heap_ok()) f = 1;
    old = a;
    a = realloc(a, wb_bytes(14));            /* 收缩：28 → 14 字，尾 14 字归还（后面是 c，在用，不合并） */
    if (a != old) f = 1;
    if (*(a - 2) != 14) f = 1;
    if (wb_head() != b - 2) f = 1;
    old = a;
    a = realloc(a, wb_bytes(19));            /* 19 字：吞并 14 字的后继，余 9 字切回 */
    if (a != old) f = 1;
    if (brk(0) != b0) f = 1;
    if (*(a - 2) != 19) f = 1;
    if (a[0] != 1 || c[0] != 3) f = 1;
    d = malloc(wb_bytes(9));                 /* 9 字：恰好落在切回的余量里 */
    if (d != a + 19) f = 1;
    if (brk(0) != b0) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(d);
    free(c);
    free(a);
    free(pad);
    wb(f);
}

/* t05b 吞并后余量 1–2 字：块头必须是合并后的字数，后面那块的数据与块头不受影响。
 * 按 need 写块头会让那 1–2 字没人认领，块链从此断开（2026-12-06 白盒首跑抓到）。 */
static void t05b(void)
{
    int *pad; int *a; int *b; int *c; int *old; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    a = malloc(wb_bytes(14));                /* 各 14 字 */
    b = malloc(wb_bytes(14));
    c = malloc(wb_bytes(14));
    a[0] = 1;
    wb_fill(c, 12, 40);
    b0 = brk(0);
    free(b);
    old = a;
    a = realloc(a, wb_bytes(27));            /* 27 字：吞并 14 字的后继得 28 字，余 1 字 → 不切，整块 28 字 */
    if (a != old) f = 1;
    if (*(a - 2) != 28) f = 1;
    if (brk(0) != b0) f = 1;
    if (wb_head() != 0) f = 1;
    if (*(c - 2) != 14) f = 1;               /* 紧随其后的块原封不动 */
    if (wb_check(c, 12, 40)) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    old = a;
    a = realloc(a, wb_bytes(14));            /* 收缩：余 14 字切回 */
    if (a != old) f = 1;
    if (*(a - 2) != 14) f = 1;
    if (wb_head() != b - 2) f = 1;
    old = a;
    a = realloc(a, wb_bytes(26));            /* 26 字：吞并后 28 字，余 2 字 → 不切，整块 28 字 */
    if (a != old) f = 1;
    if (*(a - 2) != 28) f = 1;
    if (wb_head() != 0) f = 1;
    if (*(c - 2) != 14) f = 1;
    if (wb_check(c, 12, 40)) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    old = a;
    a = realloc(a, wb_bytes(27));            /* 收缩到 27 字：余 1 字 → 不切，块头仍是 28 */
    if (a != old) f = 1;
    if (*(a - 2) != 28) f = 1;
    free(a);
    free(c);                                 /* 两块必须并成一块（中间不留没人认领的字）：从填充块末尾铺到堆顶 */
    if (wb_head() != pad - 2 + *(pad - 2)) f = 1;
    if (wb_head() + *wb_head() != wb_top()) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(pad);
    wb(f);
}

/* t06 吞并后仍差、后继贴顶：推进 brk 补差，指针不变 */
static void t06(void)
{
    int *pad; int *a; int *b; int *old; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    a = malloc(wb_bytes(14));                /* 各 14 字；b 贴顶 */
    b = malloc(wb_bytes(14));
    a[0] = 7;
    b[0] = 8;
    b0 = brk(0);
    free(b);
    old = a;
    a = realloc(a, wb_bytes(47));            /* 47 字：14 + 14 = 28 不够，差的 19 字经 brk 补 */
    if (a != old) f = 1;
    if (brk(0) != b0 + (47 - 28) * wb_stride()) f = 1;
    if (*(a - 2) != 47) f = 1;
    if (a[0] != 7) f = 1;
    if (wb_head() != 0) f = 1;
    if (wb_heap_ok()) f = 1;
    free(a);
    free(pad);
    wb(f);
}

/* t07 后继空闲但不够、又不贴顶：回退搬家；那个空闲块原样还在空闲表里 */
static void t07(void)
{
    int *pad; int *a; int *b; int *c; int *e; int *g; int *r; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    a = malloc(wb_bytes(14));                /* 各 14 字 */
    b = malloc(wb_bytes(14));
    c = malloc(wb_bytes(14));
    a[0] = 4;
    c[0] = 6;
    b0 = brk(0);
    free(b);                                 /* b 在 a、c 之间：是 a 的后继，但不贴顶 */
    r = realloc(a, wb_bytes(47));            /* 47 字：14 + 14 不够 → 搬到堆顶 */
    if (r == a) f = 1;
    if (r + 45 != wb_top()) f = 1;
    if (brk(0) != b0 + 47 * wb_stride()) f = 1;
    if (r[0] != 4 || c[0] != 6) f = 1;
    e = malloc(wb_bytes(14));                /* 首次适配：最低的够大空闲块是 a 的旧块 */
    if (e != a) f = 1;
    g = malloc(wb_bytes(14));                /* 再来一块：落到 b 原来的位置 */
    if (g != b) f = 1;
    if (brk(0) != b0 + 47 * wb_stride()) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(e);
    free(g);
    free(c);
    free(r);
    free(pad);
    wb(f);
}

/* t08 原地切尾收缩：指针不变、数据保留、尾部成为空闲块并被后续 malloc 复用 */
static void t08(void)
{
    int *pad; int *p; int *q; int *r; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    p = malloc(wb_bytes(202));               /* 贴顶 */
    wb_fill(p, 200, 100);
    b0 = brk(0);
    q = realloc(p, wb_bytes(12));            /* 原地，尾 190 字归还 */
    if (q != p) f = 1;
    if (*(p - 2) != 12) f = 1;
    if (wb_check(p, 10, 100)) f = 1;
    if (brk(0) != b0) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    r = malloc(wb_bytes(180));               /* 落进刚归还的尾部，不动 brk */
    if (r != p + 12) f = 1;
    if (brk(0) != b0) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(r);
    free(q);
    free(pad);
    wb(f);
}

/* t09 收缩余量不足 3 字：不切分，指针不变，块头保持原样；之后再扩仍走堆顶原地 */
static void t09(void)
{
    int *pad; int *p; int *old; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    p = malloc(wb_bytes(5));                 /* 贴顶 */
    p[0] = 31;
    b0 = brk(0);
    old = p;
    p = realloc(p, wb_bytes(4));             /* 余 1 字 → 不切 */
    if (p != old) f = 1;
    if (*(p - 2) != 5) f = 1;
    if (p[0] != 31) f = 1;
    if (wb_head() != 0) f = 1;
    if (brk(0) != b0) f = 1;
    old = p;
    p = realloc(p, wb_bytes(6));             /* 块头 5 字、贴顶 → 推进 1 字 */
    if (p != old) f = 1;
    if (*(p - 2) != 6) f = 1;
    if (brk(0) != b0 + wb_stride()) f = 1;
    if (p[0] != 31) f = 1;
    old = p;
    p = realloc(p, wb_bytes(5));             /* 余 1 字 → 不切，块头仍是 6 */
    if (p != old) f = 1;
    if (*(p - 2) != 6) f = 1;
    if (brk(0) != b0 + wb_stride()) f = 1;
    if (wb_heap_ok()) f = 1;
    free(p);
    free(pad);
    wb(f);
}

/* t10 非顶块回退搬家：后继在用 → 新指针、数据保留、旧块回到空闲表 */
static void t10(void)
{
    int *pad; int *a; int *b; int *c; int *r; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    a = malloc(wb_bytes(14));                /* 各 14 字；b 在用 */
    b = malloc(wb_bytes(14));
    wb_fill(a, 12, 30);
    b[0] = 5;
    b0 = brk(0);
    r = realloc(a, wb_bytes(58));            /* 后继在用、不贴顶 → 搬家 */
    if (r == a) f = 1;
    if (r + 56 != wb_top()) f = 1;
    if (brk(0) != b0 + 58 * wb_stride()) f = 1;
    if (wb_check(r, 12, 30)) f = 1;
    if (b[0] != 5) f = 1;
    c = malloc(wb_bytes(14));                /* 旧块回到空闲表：下一块就从它这里拿 */
    if (c != a) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(c);
    free(b);
    free(r);
    free(pad);
    wb(f);
}

/* t11 对齐边界序列：请求量取 1、s-1、s、s+1、2s-1、2s、2s+1、3s-1、3s、3s+1（字数 3 3 3 4 4 4 5 5 5 6）
 * 连续原地扩张、再缩回来；下方在用邻居的数据不破坏；最后余出的 3 字尾块能被下一次扩张吞并 */
static void t11(void)
{
    int ns[10];
    int *pad; int *lo; int *p; int *pb; int b_lo; int k; int s; int f;
    f = 0;
    s = wb_stride();
    ns[0] = 1; ns[1] = s - 1; ns[2] = s; ns[3] = s + 1; ns[4] = 2 * s - 1;
    ns[5] = 2 * s; ns[6] = 2 * s + 1; ns[7] = 3 * s - 1; ns[8] = 3 * s; ns[9] = 3 * s + 1;
    pad = wb_pad();
    if (pad == 0) f = 1;
    lo = malloc(wb_bytes(3));                /* 在用：下方邻居 */
    lo[0] = 77;
    b_lo = brk(0);                           /* p 的块从这里开始，贴顶 */
    p = malloc(ns[0]);                       /* 3 字 */
    pb = p;
    k = 0;
    while (k < 10) {
        p = realloc(p, ns[k]);
        if (p != pb) f = 1;
        if (brk(0) != b_lo + wb_need(ns[k]) * s) f = 1;
        if (k > 0) {
            if (wb_check(p, wb_need(ns[k - 1]) - 2, k - 1)) f = 1;
        }
        wb_fill(p, wb_need(ns[k]) - 2, k);
        k = k + 1;
    }
    k = 8;
    while (k >= 0) {                         /* 缩回来：brk 不动；块头 6 字，余量 1–2 字的不切，缩到 3 字时切出 3 字尾块 */
        p = realloc(p, ns[k]);
        if (p != pb) f = 1;
        if (brk(0) != b_lo + wb_need(ns[9]) * s) f = 1;
        if (wb_check(p, wb_need(ns[k]) - 2, k + 1)) f = 1;
        wb_fill(p, wb_need(ns[k]) - 2, k);
        k = k - 1;
    }
    if (lo[0] != 77) f = 1;
    if (*(pb - 2) != 3) f = 1;
    if (wb_head() != pb + 1) f = 1;          /* 尾块头在 pb - 2 + 3 */
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    p = realloc(p, ns[9]);                   /* 6 字：吞并这块 3 字的尾块，恰好够 */
    if (p != pb) f = 1;
    if (*(pb - 2) != 6) f = 1;
    if (wb_head() != 0) f = 1;
    if (lo[0] != 77) f = 1;
    if (wb_heap_ok()) f = 1;
    free(p);
    free(lo);
    free(pad);
    wb(f);
}

/* t12 realloc(p,0) → 0 且释放；realloc(0,n) 与 malloc(n) 同义；realloc(0,0) 与 malloc(0) 同义 */
static void t12(void)
{
    int *pad; int *p; int *q; int *r; int *z; int *y; int b0; int f;
    f = 0;
    pad = wb_pad();
    if (pad == 0) f = 1;
    p = malloc(wb_bytes(7));                 /* 贴顶 */
    p[0] = 3;
    b0 = brk(0);
    q = realloc(p, 0);
    if (q != 0) f = 1;
    if (wb_head() != p - 2) f = 1;           /* 已释放：它是唯一一块空闲区，从原来位置铺到堆顶 */
    if (wb_head() + *wb_head() != wb_top()) f = 1;
    if (brk(0) != b0) f = 1;
    r = realloc(0, wb_bytes(7));
    if (r != p) f = 1;                       /* 同一块被重新用上 */
    if (*(r - 2) != 7) f = 1;
    if (brk(0) != b0) f = 1;
    z = realloc(0, 0);                       /* 与 malloc(0) 同义：非空 */
    y = realloc(0, 0);
    if (z == 0 || y == 0) f = 1;
    if (z == y) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(z);
    free(y);
    free(r);
    free(pad);
    wb(f);
}

/* t13 混合序列完整性：确定性伪随机分配 / 扩 / 缩 / 释放 400 步，每个活块各字等于其印记；
 * 扩缩前后都验数据（公共前缀必须保住），每 25 步验一次空闲表与整堆块链 */
static void t13(void)
{
    int *ptr[24]; int len[24]; int st[24];
    int *pad; int i; int k; int op; int wl; int wn; int step; int s; int f;
    f = 0;
    s = wb_stride();
    WB_R = 12345;
    pad = wb_pad();
    if (pad == 0) f = 1;
    i = 0;
    while (i < 24) {
        ptr[i] = 0;
        len[i] = 0;
        st[i] = 0;
        i = i + 1;
    }
    step = 0;
    while (step < 400) {
        k = wb_rnd(24);
        op = wb_rnd(4);
        if (op < 2) {
            if (ptr[k] == 0) {
                len[k] = wb_rnd(50) * s + 1;             /* 1..(49s+1) tryte */
                ptr[k] = malloc(len[k]);
                if (ptr[k] == 0) {
                    f = 1;
                } else {
                    st[k] = wb_rnd(1000);
                    wb_fill(ptr[k], wb_need(len[k]) - 2, st[k]);
                }
            }
        } else if (op == 2) {
            if (ptr[k] != 0) {
                wl = wb_need(len[k]) - 2;
                if (wb_check(ptr[k], wl, st[k])) f = 1;
                len[k] = wb_rnd(50) * s + 1;
                ptr[k] = realloc(ptr[k], len[k]);
                if (ptr[k] == 0) {
                    f = 1;
                } else {
                    wn = wb_need(len[k]) - 2;
                    if (wn > wl) wn = wl;
                    if (wb_check(ptr[k], wn, st[k])) f = 1;
                    wb_fill(ptr[k], wb_need(len[k]) - 2, st[k]);
                }
            }
        } else {
            if (ptr[k] != 0) {
                if (wb_check(ptr[k], wb_need(len[k]) - 2, st[k])) f = 1;
                free(ptr[k]);
                ptr[k] = 0;
            }
        }
        if (step % 25 == 0) {
            if (wb_freelist_ok() || wb_heap_ok()) f = 1;
        }
        step = step + 1;
    }
    i = 0;
    while (i < 24) {
        if (ptr[i] != 0) {
            if (wb_check(ptr[i], wb_need(len[i]) - 2, st[i])) f = 1;
            free(ptr[i]);
            ptr[i] = 0;
        }
        i = i + 1;
    }
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(pad);
    wb(f);
}

/* t14 整堆复用：全部释放后空闲表只剩堆底一块、大小 = brk(0) - 堆底；再申请整堆成功且 brk 不动 */
static void t14(void)
{
    int *h; int *big; int b0; int total; int s; int f;
    f = 0;
    s = wb_stride();
    h = wb_head();
    if (h != wb_base()) f = 1;
    if (*(h + 1) != 0) f = 1;                /* 唯一一块：next 为空 */
    b0 = brk(0);
    total = b0 - WB_BASE;
    if (*h * s != total) f = 1;
    big = malloc(total - 2 * s);             /* 数据字数 = total / s - 2：整堆一块 */
    if (big != h + 2) f = 1;
    if (brk(0) != b0) f = 1;
    if (wb_head() != 0) f = 1;
    if (wb_heap_ok()) f = 1;
    big = realloc(big, wb_bytes(4));         /* 整堆收缩成 4 字：余量全部归还，仍是一块空闲区 */
    if (big != h + 2) f = 1;
    if (wb_head() != h + 4) f = 1;
    if (wb_freelist_ok() || wb_heap_ok()) f = 1;
    free(big);
    if (wb_head() != h) f = 1;
    if (*h * s != total) f = 1;
    wb(f);
}

static int wb_run(void)
{
    int *warm;
    WB_BASE = brk(0);
    wb(wb_head() != 0);                      /* t00 起点：堆里没有任何块 */
    warm = malloc(wb_bytes(4));              /* 先分配再释放：堆从此是「堆底一块空闲区、铺到堆顶」 */
    free(warm);
    t01();
    t02();
    t03();
    t04();
    t05();
    t05b();
    t06();
    t07();
    t08();
    t09();
    t10();
    t11();
    t12();
    t13();
    t14();
    wb(wb_head() != wb_base() || wb_freelist_ok() != 0 || wb_heap_ok() != 0);   /* t15 收尾 */
    wb_report();
    return WB_MASK != 0;
}

int main(void) { return wb_run(); }
