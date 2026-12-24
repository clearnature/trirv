/* arena.c — Arena 基础库实现（接口与所有权规则见 arena.h）。 */
#include "arena.h"

#include <stdlib.h>
#include <string.h>

/* <stdckdint.h>（C23 7.20，ADR-45 v2 放行）：实现在 cpp/c/port/stdckdint.h，各列经自己的入口找到同一份头——
 * trirv_cc 自举 -I cpp/c/port，tri-tcc -I cpp/c/port_tcc，宿主构建 -I cpp/c/port_host（三列同源：不用工具链
 * 恰好自带的那个头）。
 * 不能写引号相对路径 ../cpp/c/port/stdckdint.h：VM 的文件沙箱拒绝带 .. 的路径，自举列会 file not found
 * （2026-12-06 实测）。依赖闭包由 _build_cache.unity_deps 跟进，头文件一改缓存即失效。
 * 三列差分门禁：tests/stdckdint_diff.py（宿主对 __builtin_*_overflow + 45-trit 模型）。 */
#include <stdckdint.h>

/* 块的 data 区起点自己对齐，不依赖 malloc 的对齐类：guest 的 malloc 返回的指针实测
 * 不是字对齐的（两列 guest 编译器下都是 a % 9 == 1），宿主上也不假定 malloc 给到 16。
 * 地址运算用 size_t——宿主与两列 guest 上它都与指针同宽（单测 t00 核对）。 */
#define ARENA_PAD (ARENA_ALIGN - 1)
#define ARENA_DATA(b) ((b)->data)

static size_t arena_round_up(size_t n)
{
    size_t r = n % ARENA_ALIGN;
    return r == 0 ? n : n + (ARENA_ALIGN - r);
}

static unsigned char *arena_align_ptr(unsigned char *p)
{
    return (unsigned char *)(((size_t)p + ARENA_PAD) / ARENA_ALIGN * ARENA_ALIGN);
}

/* 请求 n 字节占用的对齐后字节数；n == 0 按 1 字节；任何块都放不下（溢出）返回 0。 */
static size_t arena_need(size_t n)
{
    size_t total;
    /* 块头 + 对齐垫 + 取整余量连同请求本身放不进 size_t 即溢出。ckd_add 只在精确结果越出 size_t 值域时
     * 报溢出（C23 7.20.1）——判定与原先的「n > ~(size_t)0 − 常量」等价，但不再依赖编译器对 ~ 的常量折叠。 */
    if (ckd_add(&total, n, sizeof(ArenaBlock) + ARENA_PAD + (ARENA_ALIGN - 1) + 1)) return 0;
    return arena_round_up(n == 0 ? 1 : n);
}

/* 取一块容量 ≥ need 的块接到当前块之后，成为新的当前块。失败返回 NULL，状态不变。 */
static ArenaBlock *arena_take_block(Arena *a, size_t need)
{
    ArenaBlock **pp = &a->spare;
    ArenaBlock *b = a->spare;
    size_t size, raw;
    while (b != NULL && b->size < need) {      /* 复用链首次适配 */
        pp = &b->next;
        b = b->next;
    }
    if (b != NULL) {
        *pp = b->next;                         /* 从复用链摘下 */
        a->nspare--;
    } else {
        /* chunk == 0（全零的 Arena、destroy 之后）取默认块：零状态本身就是可用状态 */
        size_t chunk = a->chunk == 0 ? ARENA_DEFAULT_CHUNK : a->chunk;
        size = chunk > need ? chunk : need;    /* 大请求独占整块 */
        /* 块头 + 数据区的申请尺寸：回绕就不申请。原先没有这道检查——chunk 很大时会按回绕后的小尺寸申请，
         * 而 b->size 记的是巨大值，后续按它写入就越界。 */
        if (ckd_add(&raw, sizeof(ArenaBlock) + ARENA_PAD, size)) return NULL;
        b = (ArenaBlock *)malloc(raw);
        if (b == NULL) return NULL;
        b->size = size;
        b->data = arena_align_ptr((unsigned char *)(b + 1));
        a->held += size;
        a->sys_allocs++;
    }
    if (a->cur == NULL) a->chain = b;          /* 首块 */
    else a->cur->next = b;
    b->next = NULL;
    a->cur = b;
    a->off = 0;
    a->nblocks++;
    return b;
}

void arena_init(Arena *a, size_t chunk)
{
    memset(a, 0, sizeof *a);
    a->chunk = chunk == 0 ? 0 : arena_round_up(chunk);    /* 0 = 默认块 */
}

void *arena_alloc(Arena *a, size_t n)
{
    size_t need = arena_need(n);
    size_t off;
    unsigned char *base;
    if (need == 0) return NULL;                /* 溢出：不放进去，状态不变 */
    if (a->cur == NULL) {
        if (arena_take_block(a, need) == NULL) return NULL;
    } else {
        off = arena_round_up(a->off);
        if (off > a->cur->size || a->cur->size - off < need) {
            if (arena_take_block(a, need) == NULL) return NULL;   /* 当前块尾部的余量作废到下次重置 */
        }
    }
    base = ARENA_DATA(a->cur);
    off = arena_round_up(a->off);
    a->off = off + need;
    a->live += need;
    if (a->live > a->peak) a->peak = a->live;
    return base + off;
}

void *arena_alloc_zero(Arena *a, size_t n)
{
    void *p = arena_alloc(a, n);
    if (p != NULL) memset(p, 0, n == 0 ? 1 : n);
    return p;
}

char *arena_strdup(Arena *a, const char *s)
{
    size_t len = strlen(s) + 1;
    char *p = (char *)arena_alloc(a, len);
    if (p != NULL) memcpy(p, s, len);
    return p;
}

ArenaMark arena_mark(Arena *a)
{
    ArenaMark m;
    m.block = a->cur;
    m.off = a->off;
    m.live = a->live;
    return m;
}

/* ---- W4.1d B-3：作废区毒化（默认开；2026-12-24 用户裁决反转：修掉 DEF-W41D-PA-02 后开销 ~1.04×）----
 * 默认开：arena_rewind / arena_reset 把作废区刷成 0xDD（221，一个 tryte 装得下），arena_compact 释放
 * 溢出块前也先刷整块——把「reset 之后仍读旧指针 / 读已释放块」从「读到旧值、碰巧正确」变成「读到 0xDD」
 * （Phase Arena 验收靠它：tests/arena_unit.py 在关/开两种模式下各跑一遍三列）。
 * 只刷作废区里真正分配过的部分：标记所在块的 [off, 本块水位) 与其后各块（末块到 a->off）；
 * 复用链上的块被再次取用前不再刷。
 * 显式关闭只给三件事：开销比锁、排错二分、纯基准。库用户直接 arena_poison_enable(0)；编译器侧宿主认
 * TRV_ARENA_POISON=0，guest（VM 无环境变量，vm.c envp=NULL、port_rt.c getenv 恒 NULL）认
 * --no-arena-poison。基础库不读 getenv。
 * ARENA_POISON_BYTE 可被 -D 覆写，只给单测的 --red 自证用（改成 0x00 让毒化断言必须红）。 */
#ifndef ARENA_POISON_BYTE
#define ARENA_POISON_BYTE 0xDD
#endif

static int arena_poison_mode = 1;        /* 1 = 开（默认）；arena_poison_enable(0) 显式关 */

void arena_poison_enable(int on)
{
    arena_poison_mode = on != 0;
}

static int arena_poison_on(void)
{
    return arena_poison_mode;
}

static void arena_poison_since(Arena *a, ArenaMark m, ArenaBlock *first)
{
    ArenaBlock *p;
    size_t end;
    /* 只刷标记之后真正交出去过的区段：标记所在块 [m.off, 本块水位)——同块 rewind 就是当前的 a->off，
     * 跨块时该块已弃用、刷到块尾；其后各块整块，末块 [0, a->off)。从未分配的块余量不刷（没有指针能指进去）。
     * DEF-W41D-PA-02（2026-12-24）：初版刷到块尾（cur->size - off），把块余量也刷了——3,003 行探针源的
     * 毒化开销 9.0×（3.72e9 → 33.35e9 步），整份 cc/cc.c 的毒化自编译（锁 C2）因此跑不完。 */
    if (m.block != NULL) {
        end = a->cur == m.block ? a->off : m.block->size;
        if (end > m.off) memset(ARENA_DATA(m.block) + m.off, ARENA_POISON_BYTE, end - m.off);
    }
    for (p = first; p != NULL; p = p->next) {
        if (p == a->cur) {
            if (a->off > 0) memset(ARENA_DATA(p), ARENA_POISON_BYTE, a->off);
            break;
        }
        memset(ARENA_DATA(p), ARENA_POISON_BYTE, p->size);
    }
}

void arena_rewind(Arena *a, ArenaMark m)
{
    ArenaBlock *first;
    ArenaBlock *p;
    size_t n = 0;
    /* 标记打在空池上（m.block == NULL）：整条块链都作废，回到全零状态——首块的 next 落在
     * chain 上而不是某个块的 next 里。2026-12-05：初版直接读 m.block->next，空池标记即
     * 空指针解引用（宿主 SEGV；guest 读零页后静默带着坏链继续）。 */
    first = m.block != NULL ? m.block->next : a->chain;
    if (arena_poison_on()) arena_poison_since(a, m, first);   /* 先刷再挂复用链：整块作废区一次刷完 */
    if (first != NULL) {
        for (p = first; p != NULL; p = p->next) n++;
        if (a->spare == NULL) a->spare = first;
        else {
            for (p = a->spare; p->next != NULL; p = p->next) { }   /* 接到复用链尾，保持分配序 */
            p->next = first;
        }
        if (m.block != NULL) m.block->next = NULL;
        else a->chain = NULL;
        a->nspare += n;
        a->nblocks -= n;
    }
    a->cur = m.block;
    a->off = m.off;
    a->live = m.live;
}

void arena_reset(Arena *a)
{
    ArenaMark m;
    if (a->chain == NULL) return;
    m.block = a->chain;
    m.off = 0;
    m.live = 0;
    arena_rewind(a, m);
}

void arena_compact(Arena *a, size_t keep)
{
    ArenaBlock **pp = &a->spare;
    size_t total = 0;
    while (*pp != NULL) {
        ArenaBlock *b;
        total += (*pp)->size;
        if (total > keep) {                    /* 从这块起（含）全部释放 */
            b = *pp;
            *pp = NULL;
            while (b != NULL) {
                ArenaBlock *next = b->next;
                /* 溢出块释放前先刷整块（块在复用链上，高水位不单记；毒化开时才付这份代价） */
                if (arena_poison_on()) memset(ARENA_DATA(b), ARENA_POISON_BYTE, b->size);
                a->held -= b->size;
                a->nspare--;
                free(b);
                b = next;
            }
            return;
        }
        pp = &(*pp)->next;
    }
}

void arena_destroy(Arena *a)
{
    ArenaBlock *b = a->chain;
    ArenaBlock *next;
    while (b != NULL) {
        next = b->next;
        free(b);
        b = next;
    }
    b = a->spare;
    while (b != NULL) {
        next = b->next;
        free(b);
        b = next;
    }
    memset(a, 0, sizeof *a);
}

/* 返回首个被违反的不变量编号（0 = 一致）。此前按位累加各项违例——本征方言里 |= 是
 * 逐 trit 取 max，多项同时违反时的「位码」在 guest 上不成立（1 | 2 == 2）；单违例的编号
 * 不变。2026-12-05：实现标准锁定的位运算锁（tests/selfhost_std_lock.py E 条）。 */
int arena_check(const Arena *a)
{
    const ArenaBlock *p;
    size_t n = 0, held = 0;
    int seen_cur = 0;
    size_t fuel = a->nblocks + a->nspare + 2;     /* 步数上限：链上有环即判坏，不空转 */
    if (a->chain == NULL || a->cur == NULL) {     /* 只有「全零」这一种无块状态是合法的 */
        return (a->chain == NULL && a->cur == NULL && a->off == 0 && a->live == 0) ? 0 : 1;
    }
    for (p = a->chain; p != NULL; p = p->next) {  /* 走完整条链：容量与计数按全链核 */
        n++;
        held += p->size;
        if (p == a->cur) seen_cur = 1;
        if (fuel-- == 0) return 64;
    }
    if (!seen_cur || a->cur->next != NULL) return 1;        /* cur 在链上且是链尾 */
    if (n != a->nblocks) return 2;
    if (a->off > a->cur->size) return 16;
    if (a->live > held) return 32;                          /* 存活字节不超过链上容量 */
    n = 0;
    for (p = a->spare; p != NULL; p = p->next) {
        n++;
        held += p->size;
        if (fuel-- == 0) return 64;
    }
    if (n != a->nspare) return 4;
    if (held != a->held) return 8;
    return 0;
}

/* ---------------------------------------------------------------- 双池 */
void arena_set_init(ArenaSet *s, size_t retain)
{
    arena_init(&s->persistent, 0);
    arena_init(&s->scoped, 0);
    s->retain = retain;
}

void *arena_palloc(ArenaSet *s, size_t n)
{
    return arena_alloc(&s->persistent, n);
}

void *arena_palloc_zero(ArenaSet *s, size_t n)
{
    return arena_alloc_zero(&s->persistent, n);
}

void *arena_salloc(ArenaSet *s, size_t n)
{
    return arena_alloc(&s->scoped, n);
}

size_t arena_fn_end(ArenaSet *s)
{
    size_t freed = s->scoped.live;
    arena_reset(&s->scoped);
    arena_compact(&s->scoped, s->retain);
    return freed;
}

void arena_set_destroy(ArenaSet *s)
{
    arena_destroy(&s->persistent);
    arena_destroy(&s->scoped);
    s->retain = 0;
}
