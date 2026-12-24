/* arena_unit.c — Arena 基础库单元测试（三列同源：宿主 gcc/clang、trirv_cc、tri-tcc）。
 *
 * 白盒：直接读 Arena 的计数字段（live/peak/held/nblocks/nspare/sys_allocs），每个阶段调
 * arena_check 核对不变量。输出只有 PASS/FAIL 行与一行汇总，不含任何与目标相关的数值——
 * 三列输出逐字节相同；退出码 = 失败数。期望值一律按 ARENA_ALIGN 现算（块容量 = 对齐后
 * 的需求），不写死宿主数字。只用 printf 的 %s 与 string.h 的 memset/strcmp（guest 具备）。 */
#include <stdio.h>
#include <string.h>
#include "arena.c"

static int n_pass, n_fail;

static void check(int cond, const char *name)
{
    if (cond) {
        n_pass++;
        printf("PASS %s\n", name);
    } else {
        n_fail++;
        printf("FAIL %s\n", name);
    }
}

/* 与实现相同的对齐取整：期望值现算 */
static size_t up(size_t n)
{
    size_t r = n % ARENA_ALIGN;
    return r == 0 ? n : n + (ARENA_ALIGN - r);
}

/* size_t 的最大值在运行期求，不写成 ~(size_t)0：tri-tcc 的常量折叠是 64 位二进制模型，常量表达式里的
 * ~(size_t)0 会折成 2^64-1，落到 45-trit 目标上回绕成约 7.2×10^20——并不是 size_t 的最大值（2026-12-06 实测）。 */
static size_t umax(void)
{
    size_t z = 0;
    z = ~z;
    return z;
}

static int aligned(const void *p)
{
    return (size_t)p % ARENA_ALIGN == 0;
}

static int filled(const unsigned char *p, size_t n, int v)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (p[i] != (unsigned char)v) return 0;
    }
    return 1;
}

static unsigned char *obj[64];
static unsigned char val[64];
static size_t size_[64];
static char *interned[200];

/* 分配并记下模式，供事后核对内容 */
static void take(Arena *a, size_t n, size_t idx, unsigned char v)
{
    obj[idx] = (unsigned char *)arena_alloc(a, n);
    val[idx] = v;
    size_[idx] = n;
    if (obj[idx] != NULL) memset(obj[idx], v, n);
}

static int all_intact(size_t count)
{
    size_t i;
    for (i = 0; i < count; i++) {
        if (obj[i] == NULL || !aligned(obj[i]) || !filled(obj[i], size_[i], val[i])) return 0;
    }
    return 1;
}

static void test_basics(void)
{
    Arena a;
    unsigned char *p, *q, *z;
    char *s;
    size_t live0;

    check(sizeof(size_t) == sizeof(void *) && ARENA_ALIGN == up(ARENA_ALIGN) && ARENA_ALIGN > 0,
          "t00 size_t is pointer-width (address casts lossless), alignment sane");
    arena_init(&a, 144);
    check(a.chunk == 144 && a.chain == NULL && a.live == 0 && a.held == 0 && arena_check(&a) == 0,
          "t01 init: chunk rounded up, empty arena");
    p = (unsigned char *)arena_alloc(&a, 1);
    check(p != NULL && aligned(p), "t01 alloc(1): aligned");
    check(a.live == ARENA_ALIGN && a.nblocks == 1 && a.sys_allocs == 1 && a.held == 144,
          "t01 alloc(1): accounting, first block, one malloc");
    q = (unsigned char *)arena_alloc(&a, 0);
    check(q != NULL && q == p + ARENA_ALIGN && a.live == 2 * ARENA_ALIGN,
          "t01 alloc(0): one byte, unique pointer");
    memset(p, 42, 1);
    memset(q, 43, 1);

    live0 = a.live;
    z = (unsigned char *)arena_alloc_zero(&a, 40);
    check(z != NULL && filled(z, 40, 0) && a.live == live0 + up(40),
          "t01 alloc_zero: zeroed, accounting");
    s = arena_strdup(&a, "hello, arena");
    check(s != NULL && strcmp(s, "hello, arena") == 0 && a.live == live0 + up(40) + up(13),
          "t01 strdup: content, accounting");
    check(p[0] == 42 && q[0] == 43 && arena_check(&a) == 0, "t01 earlier objects intact, invariants hold");

    arena_destroy(&a);
    check(a.held == 0 && a.nblocks == 0 && a.nspare == 0 && a.chain == NULL && arena_check(&a) == 0,
          "t01 destroy: everything released, back to the zero state");
    q = (unsigned char *)arena_alloc(&a, 8);
    check(q != NULL && a.nblocks == 1 && a.cur->size == ARENA_DEFAULT_CHUNK,
          "t01 zeroed arena (after destroy) is usable with the default chunk");
    arena_destroy(&a);

    arena_init(&a, 0);
    p = (unsigned char *)arena_alloc(&a, 1);
    check(a.chunk == 0 && p != NULL && a.cur->size == ARENA_DEFAULT_CHUNK
          && ARENA_DEFAULT_CHUNK % ARENA_ALIGN == 0,
          "t02 chunk==0: default 4320 words, multiple of alignment");
    arena_destroy(&a);
}

static void test_blocks(void)
{
    Arena a;
    size_t slots = 144 / ARENA_ALIGN;     /* 满槽对象数：首块恰好填满 */
    size_t n = 0, i;
    size_t sys0;
    int ok;

    arena_init(&a, 144);
    for (i = 0; i < slots; i++) take(&a, (size_t)ARENA_ALIGN, n++, (unsigned char)(i + 1));
    check(n == slots && a.live == slots * ARENA_ALIGN && a.nblocks == 1 && a.sys_allocs == 1,
          "t03 first block filled exactly");
    take(&a, (size_t)ARENA_ALIGN, n++, 60);
    check(a.nblocks == 2 && a.sys_allocs == 2 && a.held == 288, "t03 overflow into second block");

    take(&a, 1000, n++, 77);
    check(a.nblocks == 3 && a.sys_allocs == 3 && a.held == 288 + up(1000) && a.cur->size == up(1000),
          "t03 large request owns a whole block of its aligned size");
    take(&a, (size_t)ARENA_ALIGN, n++, 78);
    check(a.nblocks == 4 && a.sys_allocs == 4,
          "t03 small object after an exhausted large block opens a new block");

    sys0 = a.sys_allocs;
    for (i = 0; i < 30; i++) take(&a, (i * 7) % 53 + 1, n++, (unsigned char)(i + 100));
    ok = a.sys_allocs > sys0 && all_intact(n) && arena_check(&a) == 0;
    check(ok, "t03 many mixed-size objects: aligned, non-overlapping, intact, invariants hold");
    arena_destroy(&a);
}

static void test_rewind(void)
{
    Arena a;
    ArenaMark mark;
    unsigned char *keep, *b1, *b2, *b3, *c1, *c2, *c3, *p0, *p1;
    size_t live0, nb0, sa0;

    arena_init(&a, 144);
    keep = (unsigned char *)arena_alloc(&a, 24);
    memset(keep, 5, 24);
    mark = arena_mark(&a);
    live0 = a.live;
    nb0 = a.nblocks;

    b1 = (unsigned char *)arena_alloc(&a, 300);
    b2 = (unsigned char *)arena_alloc(&a, 24);
    b3 = (unsigned char *)arena_alloc(&a, 500);
    sa0 = a.sys_allocs;
    check(b1 != NULL && b2 != NULL && b3 != NULL && a.nblocks == nb0 + 3 && a.nspare == 0,
          "t05 allocations after the mark open new blocks");
    memset(b1, 1, 300);
    memset(b3, 3, 500);

    arena_rewind(&a, mark);
    check(a.live == live0 && a.nblocks == nb0 && a.nspare == 3 && a.cur == mark.block
          && a.off == mark.off && a.held == 144 + up(300) + 144 + up(500)
          && arena_check(&a) == 0,
          "t05 rewind: accounting rolled back, blocks moved to the spare list");
    check(filled(keep, 24, 5), "t05 object allocated before the mark is intact");

    c1 = (unsigned char *)arena_alloc(&a, 300);
    c2 = (unsigned char *)arena_alloc(&a, 24);
    c3 = (unsigned char *)arena_alloc(&a, 500);
    check(c1 == b1 && c2 == b2 && c3 == b3 && a.sys_allocs == sa0 && a.nspare == 0,
          "t05 replaying the same sequence: zero malloc, same addresses reused");
    arena_destroy(&a);

    /* 块内回退（不开新块）：只退回本块里标记之后的字节，链与复用链都不动 */
    arena_init(&a, 144);
    take(&a, 16, 0, 8);
    mark = arena_mark(&a);
    live0 = a.live;
    p0 = (unsigned char *)arena_alloc(&a, 8);
    memset(p0, 1, 8);
    take(&a, 8, 1, 10);
    arena_rewind(&a, mark);
    check(a.live == live0 && a.cur == mark.block && a.off == mark.off && a.nblocks == 1
          && a.nspare == 0 && arena_check(&a) == 0, "t05 in-block rewind");
    take(&a, 8, 2, 11);
    check(obj[2] == p0 && filled(obj[0], 16, 8), "t05 in-block rewind: next allocation lands on the mark");
    arena_destroy(&a);

    /* 空池上打标记再回退：回到全零状态，开出的块进复用链。2026-12-05 补——M0 的 48 项没有这条：
     * 初版 rewind 直接读 m.block->next，标记打在空池上时 m.block == NULL（宿主 UBSan+ASan 实测
     * SEGV；guest 上读零页静默继续）。TypeCtx 接 Arena 后，全新上下文第一次解析类型就走这条路。 */
    arena_init(&a, 0);
    mark = arena_mark(&a);
    check(mark.block == NULL && mark.off == 0 && mark.live == 0, "t05 mark on an empty arena has no current block");
    p0 = (unsigned char *)arena_alloc(&a, 24);
    sa0 = a.sys_allocs;
    check(p0 != NULL && a.nblocks == 1, "t05 empty-mark: the first allocation opens one block");
    arena_rewind(&a, mark);
    check(a.chain == NULL && a.cur == NULL && a.off == 0 && a.live == 0 && a.nblocks == 0
          && a.nspare == 1 && arena_check(&a) == 0, "t05 empty-mark rewind: back to the empty state, block kept as spare");
    p1 = (unsigned char *)arena_alloc(&a, 16);
    check(p1 == p0 && a.sys_allocs == sa0 && arena_check(&a) == 0, "t05 empty-mark rewind: next allocation reuses the spare block");
    /* 空池标记回退后再 reset：仍然全零 */
    arena_rewind(&a, mark);
    arena_reset(&a);
    check(a.chain == NULL && a.cur == NULL && arena_check(&a) == 0, "t05 empty-mark rewind then reset: still empty");
    arena_destroy(&a);
}

static void test_reset_compact(void)
{
    Arena a;
    Arena bad;
    size_t slots = 144 / ARENA_ALIGN;
    size_t i, peak, held, sa0;

    arena_init(&a, 144);
    for (i = 0; i < 3 * slots; i++) take(&a, (size_t)ARENA_ALIGN, i % 64, (unsigned char)(i % 200 + 1));
    check(a.nblocks == 3 && a.held == 432 && a.nspare == 0, "t06 three blocks");
    peak = a.peak;
    held = a.held;
    sa0 = a.sys_allocs;

    arena_reset(&a);
    check(a.live == 0 && a.cur == a.chain && a.off == 0 && a.nblocks == 1 && a.nspare == 2
          && a.peak == peak && a.held == held && arena_check(&a) == 0,
          "t06 reset: live 0, first block only, peak/held kept");
    for (i = 0; i < 3 * slots; i++) take(&a, (size_t)ARENA_ALIGN, i % 64, (unsigned char)(i % 200 + 1));
    check(a.sys_allocs == sa0 && a.live == peak, "t06 next generation of the same size: zero malloc");

    arena_reset(&a);
    arena_compact(&a, 200);
    check(a.nspare == 1 && a.held == 288 && arena_check(&a) == 0,
          "t06 compact(200): keep 144 bytes, free the rest");
    arena_compact(&a, 0);
    check(a.nspare == 0 && a.held == 144 && arena_check(&a) == 0,
          "t06 compact(0): spare list fully released");
    sa0 = a.sys_allocs;
    for (i = 0; i < 3 * slots; i++) take(&a, (size_t)ARENA_ALIGN, i % 64, 1);
    check(a.sys_allocs == sa0 + 2, "t06 after compact the next generation mallocs again");
    check(all_intact(3 * slots), "t06 objects intact after regenerating");

    /* arena_check 必须能红：逐个计数器拨错，返回对应编号（单违例；编号不是位码） */
    bad = a;
    bad.nblocks++;
    check(arena_check(&bad) == 2, "t06 arena_check red: nblocks mismatch -> 2");
    bad = a;
    bad.nspare = (size_t)1;
    check(arena_check(&bad) == 4, "t06 arena_check red: nspare mismatch -> 4");
    bad = a;
    bad.held = a.held + 1;
    check(arena_check(&bad) == 8, "t06 arena_check red: held mismatch -> 8");
    bad = a;
    bad.cur = a.chain;                     /* 只留「cur 不是链尾」这一处错，其余计数自洽 */
    check(arena_check(&bad) == 1, "t06 arena_check red: cur not the chain tail -> 1");
    bad = a;
    bad.off = a.cur->size + 1;
    check(arena_check(&bad) == 16, "t06 arena_check red: off out of the block -> 16");

    arena_reset(&a);
    arena_reset(&a);                       /* 幂等 */
    check(a.live == 0 && a.nblocks == 1 && arena_check(&a) == 0, "t06 reset is idempotent");
    arena_destroy(&a);
}

static void test_overflow(void)
{
    Arena a;
    size_t live0, sa0;
    unsigned char *p;

    arena_init(&a, 144);
    p = (unsigned char *)arena_alloc(&a, 10);
    live0 = a.live;
    sa0 = a.sys_allocs;
    check(p != NULL && arena_alloc(&a, umax()) == NULL && arena_alloc(&a, umax() - 4) == NULL,
          "t07 oversized request returns NULL");
    check(a.live == live0 && a.sys_allocs == sa0 && a.nblocks == 1 && a.off == up(10)
          && arena_check(&a) == 0, "t07 failed request leaves the arena unchanged");
    p = (unsigned char *)arena_alloc(&a, 8);
    check(p != NULL && a.live == live0 + up(8), "t07 arena still works afterwards");
    arena_destroy(&a);

    /* 块头 + 数据区的申请尺寸回绕：chunk 取「最大值向下对齐」——请求本身合法（10 字节），但块头 + chunk
     * 放不进 size_t。原先这里没有检查：按回绕后的小尺寸申请、b->size 却记着巨大值。 */
    arena_init(&a, up(umax() - (ARENA_ALIGN - 1)));
    check(a.chunk > umax() - ARENA_ALIGN && arena_alloc(&a, 10) == NULL,
          "t07 oversized chunk: allocation refused instead of a wrapped malloc size");
    check(a.nblocks == 0 && a.sys_allocs == 0 && a.chain == NULL && a.held == 0 && arena_check(&a) == 0
          && arena_alloc(&a, 10) == NULL,
          "t07 oversized chunk: refused allocation leaves the arena unchanged");
    arena_destroy(&a);
}

static void test_set(void)
{
    ArenaSet s;
    unsigned char *p1, *p2, *s1, *s2, *big;
    size_t live, peak, freed, sa, i;

    arena_set_init(&s, 144);
    arena_init(&s.persistent, 144);
    arena_init(&s.scoped, 144);

    p1 = (unsigned char *)arena_palloc(&s, 16);
    memset(p1, 9, 16);
    s1 = (unsigned char *)arena_salloc(&s, 32);
    memset(s1, 3, 32);
    live = s.scoped.live;
    peak = s.scoped.peak;
    freed = arena_fn_end(&s);
    check(freed == live && s.scoped.live == 0 && s.scoped.peak == peak
          && arena_check(&s.scoped) == 0 && arena_check(&s.persistent) == 0,
          "t08 fn_end: freed == live, peak kept, invariants hold");
    check(filled(p1, 16, 9), "t08 persistent object survives the scoped reset");

    sa = s.scoped.sys_allocs;
    s2 = (unsigned char *)arena_salloc(&s, 32);
    check(s2 == s1 && s.scoped.sys_allocs == sa, "t08 next function reuses the same block, zero malloc");
    p2 = (unsigned char *)arena_palloc(&s, 8);
    check(p2 == p1 + up(16) && filled(p1, 16, 9), "t08 persistent pool keeps growing in place");

    big = (unsigned char *)arena_salloc(&s, 1000);
    freed = arena_fn_end(&s);
    check(big != NULL && freed == up(32) + up(1000) && s.scoped.held == 144 && s.scoped.nspare == 0
          && arena_check(&s.scoped) == 0, "t08 retain limit: oversized block is really released");
    arena_set_destroy(&s);

    /* 200 个函数：第 i 个在临时池要 (i % 7 + 1) * 24 字节（1 或 2 块），并在持久池驻留一个串 */
    arena_set_init(&s, 288);               /* 保留 2 块的容量 */
    arena_init(&s.persistent, 144);
    arena_init(&s.scoped, 144);
    for (i = 0; i < 200; i++) {
        size_t want = ((i % 7) + 1) * 24;
        unsigned char *b = (unsigned char *)arena_salloc(&s, want);
        if (b == NULL) break;
        memset(b, (int)(i % 100 + 1), want);
        arena_fn_end(&s);
        interned[i] = arena_strdup(&s.persistent, "sym");
    }
    check(i == 200 && s.scoped.sys_allocs <= 2, "t09 200 functions later: scoped mallocs bounded");
    check(s.persistent.live == 200 * up(4), "t09 persistent pool grows monotonically (200 strings)");
    check(s.scoped.held == 144 + up(168) && s.scoped.live == 0 && s.scoped.peak == up(168),
          "t09 scoped peak = largest single function, independent of function count");
    check(interned[199] != NULL && strcmp(interned[199], "sym") == 0 && strcmp(interned[0], "sym") == 0
          && arena_check(&s.scoped) == 0 && arena_check(&s.persistent) == 0,
          "t09 interned strings intact, invariants hold");
    arena_set_destroy(&s);
    check(s.persistent.held == 0 && s.scoped.held == 0, "t09 set_destroy releases both pools");
}

/* W4.1d B-3：作废区毒化开关。三列统一经 argv 开关（guest 无环境变量：VM envp=NULL、getenv 恒 NULL）：
 * 可执行文件带 --poison 即开；宿主与两列 guest 各在「关 / 开」两种模式下跑一遍（python 驱动），同一模式下
 * 三列输出必须逐字节相同。读作废区是白盒的故意行为：开关关着读到旧值，开着必须是 0xDD。 */
static void test_poison(int on)
{
    Arena a;
    ArenaMark mark;
    unsigned char *keep, *tail, *big;

    /* 1) 块内回退：标记在同一块里，作废区 = 标记之后的字节 */
    arena_init(&a, 144);
    keep = (unsigned char *)arena_alloc(&a, 32);
    memset(keep, 7, 32);
    mark = arena_mark(&a);
    tail = (unsigned char *)arena_alloc(&a, 40);
    check(keep != NULL && tail != NULL, "t10 poison: in-block allocation after the mark");
    memset(tail, 9, 40);
    arena_rewind(&a, mark);
    check(filled(keep, 32, 7), "t10 poison: live region before the mark is never touched");
    check(on ? filled(tail, 40, 0xDD) : filled(tail, 40, 9), "t10 poison: in-block voided region follows the switch");
    check(a.live == up(32) && arena_check(&a) == 0, "t10 poison: rewind bookkeeping independent of the switch");
    memset(tail, 9, 40);                    /* 复用同一区域，内容重新有效 */

    /* 2) 跨块回退：标记之后开的块整块作废，挂到复用链 */
    big = (unsigned char *)arena_alloc(&a, 300);
    check(big != NULL && a.nblocks == 2, "t10 poison: a large allocation after the mark opens a block");
    memset(big, 5, 300);
    arena_rewind(&a, mark);
    check(on ? filled(big, 300, 0xDD) : filled(big, 300, 5), "t10 poison: blocks after the mark are voided whole");
    check(a.nspare == 1 && arena_check(&a) == 0, "t10 poison: voided block is on the spare list");

    /* 3) reset：首块整块作废（live 归 0），块留在链上 */
    arena_reset(&a);
    check(on ? filled(keep, 32, 0xDD) && filled(tail, 40, 0xDD) : filled(keep, 32, 7),
          "t10 poison: reset voids the retained first block");
    check(a.live == 0 && a.nblocks == 1 && a.nspare == 1 && arena_check(&a) == 0,
          "t10 poison: reset keeps the first block");

    /* 4) 毒化之后的分配照常可写：开关不影响复用，零新 malloc */
    keep = (unsigned char *)arena_alloc_zero(&a, 32);
    big = (unsigned char *)arena_alloc_zero(&a, 300);
    check(keep != NULL && big != NULL && filled(keep, 32, 0) && filled(big, 300, 0)
          && a.sys_allocs <= 2 && arena_check(&a) == 0, "t10 poison: allocations after reset reuse voided memory");
    arena_destroy(&a);
    check(a.held == 0, "t10 poison: destroy releases everything");

    /* 5) 嵌套回退（DEF-W41D-PA-02 收口）：m1 → 分配 → m2 → 分配 → 回退 m2 → 复用改分配 → 回退 m1。
     *    凡 m1 之后交出去过的字节（含回退 m2 后又被重新分配的那段）都必须回到 0xDD（开）/保留最后一次写入（关）。 */
    {
        Arena b;
        ArenaMark m1, m2;
        unsigned char *p1, *p2, *p3, *pb;
        arena_init(&b, 1440);
        p1 = (unsigned char *)arena_alloc(&b, 24);
        memset(p1, 1, 24);
        m1 = arena_mark(&b);
        p2 = (unsigned char *)arena_alloc(&b, 30);
        memset(p2, 2, 30);
        m2 = arena_mark(&b);
        p3 = (unsigned char *)arena_alloc(&b, 36);
        memset(p3, 3, 36);
        arena_rewind(&b, m2);
        check(on ? filled(p3, 36, 0xDD) && filled(p2, 30, 2) : filled(p3, 36, 3),
              "t11 poison: nested rewind to the inner mark leaves the outer region intact");
        p3 = (unsigned char *)arena_alloc(&b, 36);
        memset(p3, 4, 36);
        pb = (unsigned char *)arena_alloc(&b, 3000);
        memset(pb, 7, 3000);
        check(pb != NULL && b.nblocks == 2, "t11 poison: an allocation after the nested reuse opens a block");
        arena_rewind(&b, m1);
        check(on ? filled(p2, 30, 0xDD) && filled(p3, 36, 0xDD) && filled(pb, 3000, 0xDD)
                 : filled(p2, 30, 2) && filled(p3, 36, 4) && filled(pb, 3000, 7),
              "t11 poison: rewind to the outer mark voids inner allocations, their reuse and blocks opened since");
        check(filled(p1, 24, 1) && b.nblocks == 1 && b.nspare == 1 && arena_check(&b) == 0,
              "t11 poison: bytes before the outer mark stay live; voided block is on the spare list");
        arena_destroy(&b);
        check(b.held == 0, "t11 poison: destroy releases everything");
    }
}

int main(int argc, char **argv)
{
    /* W4.1d 策略（2026-12-24 用户裁决）：毒化默认开；--no-poison 显式关（只给开销比对比 / 排错二分） */
    int on = !(argc > 1 && strcmp(argv[1], "--no-poison") == 0);

    arena_poison_enable(on);
    test_poison(on);
    test_basics();
    test_blocks();
    test_rewind();
    test_reset_compact();
    test_overflow();
    test_set();
    printf("Arena unit: %d PASS / %d FAIL\n", n_pass, n_fail);
    return n_fail;
}
