/* arena.h — Arena 基础库接口（路线 B：蓝图 §二 ctx/ 子系统的地基，M0 交付物）。
 *
 * 两种生命周期、两个池（ArenaSet）：
 *   - 全局持久池 persistent：符号表、全局 Type*、字符串驻留表——整次编译存活；
 *   - 函数级临时池 scoped：函数体局部 AST、局部作用域、临时 HIR 节点——每个函数
 *     完成代码生成与发射后 arena_fn_end() 立即重置。自举堆峰值因此从
 *     O(整份源码的 AST) 降到 O(单个最大函数)。
 *
 * 所有权：Arena 没有单对象释放。池内指针的有效期 = 该池的下一次 reset / rewind /
 * destroy。从持久池取的对象在临时池重置后依然有效；反过来（持久对象里存临时池
 * 指针）会悬空——Arena 无法追踪，由调用方保证。
 *
 * 内存来源只有 malloc/free。块用完不还给系统，进复用链留给下一代（函数）用；
 * arena_compact 按上限把复用链里超出的整块真正释放。
 *
 * 毒化开关（W4.1d B-3，**默认开**；2026-12-24 用户裁决）：rewind/reset/compact 释放前把作废区刷成 0xDD——
 * 违反上面所有权规则（reset 之后仍读旧指针）的代码会读到 0xDD 而不是旧值。DEF-W41D-PA-02 修后开销 ~1.04×。
 * 显式关（开销比锁 / 排错二分 / 纯基准）：库用户 arena_poison_enable(0)；编译器侧宿主认 TRV_ARENA_POISON=0，
 * guest（VM 无环境变量）认 --no-arena-poison。
 * 按生命周期分段的 Phase Arena（P_LABEL / P_WRITE_TEMP / …）只收「固定大小或块式增长、无单个早释放、
 * 无 realloc」的对象；reset 点 = 该池最后一个读者之后（见 docs/arch/w41d-object-lifecycle.md）。
 *
 * M2 之前与 trirv_type 同置 cc/ 顶层，归属蓝图 §二 的 ctx/ 子系统。
 * 实现标准：STD-TRV-SELFHOST-03 v2（C23 精选工程子集，ADR-45 v2）。
 */
#ifndef TRIRV_ARENA_H
#define TRIRV_ARENA_H

#include <stddef.h>

/* ADR-45 v2 垫片（2026-12-06）：实现基线放行原生 bool / true / false / nullptr（C23 关键字）。标准档位
 * 早于 C23 的编译列里它们不是关键字——宿主产物构建就是 -std=gnu11（tests/_build_cache.py）；宿主
 * -std=c23 与 trirv_cc（C23 模式）原生支持。这里按档位补成等价写法，各列编的是同一份源码。全套 #ifndef：
 * 命令行 -D 优先，也不与内建定义冲突（tri-tcc 默认模式报 199901L，但原生就认这四个词，2026-12-06 实测——
 * 垫片对它只是无害冗余；tri-tcc 本体冻结，ADR-17）。bool 一律落 _Bool（1 tryte）——各列输出要逐字节
 * 一致，不要用 int 代替。 */
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L
#ifndef bool
#define bool _Bool
#endif
#ifndef true
#define true 1
#endif
#ifndef false
#define false 0
#endif
#ifndef nullptr
#define nullptr ((void *)0)
#endif
#endif

/* 对齐按目标模型判定，不看厂商宏（trirv_cc 定义 __TRIRV__、tri-tcc 定义 __trirv，
 * 两列口径不一致）：指针宽 9 tryte 即 TriRV 目标——字 = 9 tryte，所有非 char 对象
 * 对齐 9，guest malloc 返回字指针；否则按宿主，64 位取 16（覆盖 __int128 /
 * long double），32 位取 8。 */
#define ARENA_ALIGN ((sizeof(void *) == (size_t)9) ? (size_t)9 \
                    : (sizeof(void *) > (size_t)4 ? (size_t)16 : (size_t)8))

/* 常规块的容量：4320 个字（设计常数取三进制口径，不用 2^n），随字长自适应——
 * 宿主 64 位 34,560 B，guest 38,880 tryte。arena_init(chunk == 0) 时采用。 */
#define ARENA_DEFAULT_CHUNK ((size_t)4320 * sizeof(void *))

typedef struct ArenaBlock {
    struct ArenaBlock *next;   /* 在块链上：链序；在复用链上：复用链序 */
    size_t size;               /* data 区容量（字节） */
    unsigned char *data;       /* data 区起点：自己算出的对齐地址，不依赖 malloc 的对齐类 */
} ArenaBlock;

typedef struct ArenaMark {
    ArenaBlock *block;         /* 打标记时的当前块 */
    size_t off;                /* 打标记时当前块内已用到的偏移 */
    size_t live;               /* 打标记时的存活字节 */
} ArenaMark;

typedef struct Arena {
    ArenaBlock *chain;         /* 块链首块；NULL = 还没有任何块（全新、destroy 之后或全零状态） */
    ArenaBlock *cur;           /* 当前分配块，恒为块链尾 */
    ArenaBlock *spare;         /* 复用链：rewind/reset 腾出的整块，下次分配优先复用 */
    size_t off;                /* cur 内已用到字节（data 区偏移，未对齐） */
    size_t chunk;              /* 常规块容量；0 = 默认块；更大的请求独占整块 */
    size_t live;               /* 当前存活字节（按对齐后计） */
    size_t peak;               /* live 的历史峰值；reset 不清零 */
    size_t held;               /* 本 Arena 当前占着的堆字节（块链 + 复用链的 data 区） */
    size_t nblocks;            /* 块链上的块数 */
    size_t nspare;             /* 复用链上的块数 */
    size_t sys_allocs;         /* malloc 调用累计——验证复用是否生效 */
} Arena;

typedef struct ArenaSet {
    Arena persistent;          /* 全局持久池 */
    Arena scoped;              /* 函数级临时池 */
    size_t retain;             /* 函数结束后 scoped 保留的容量上限；超出的整块释放 */
} ArenaSet;

/* Arena 是普通数据：全零状态就是合法可用的（chunk = 默认块）；arena_init 只是定块大小。
 * destroy 把 Arena 清回全零。 */
void arena_init(Arena *a, size_t chunk);
void *arena_alloc(Arena *a, size_t n);           /* n == 0 按 1 字节；失败返回 NULL，状态不变 */
void *arena_alloc_zero(Arena *a, size_t n);
char *arena_strdup(Arena *a, const char *s);
ArenaMark arena_mark(Arena *a);
void arena_rewind(Arena *a, ArenaMark m);        /* 其后分配的字节全部作废；标记须先于 reset/destroy 使用 */
void arena_reset(Arena *a);                      /* 代际重置：块转入复用链，peak 保留 */
void arena_compact(Arena *a, size_t keep);       /* 复用链累计超过 keep 字节的整块起全部释放 */
void arena_destroy(Arena *a);
void arena_poison_enable(int on);                /* W4.1d B-3：作废区毒化开关（默认开；传 0 显式关） */
int arena_check(const Arena *a);                 /* 不变量自检：0 = 一致；否则返回首个被违反的编号
                                                   * 1 cur 非链尾 / 2 nblocks 不符 / 4 nspare 不符 / 8 held 不符 /
                                                   * 16 off 越界 / 32 live 越界 / 64 链上有环。
                                                   * 编号不是位码（本征方言无按位或）：多项同时违反只报最前一项 */

void arena_set_init(ArenaSet *s, size_t retain);
void *arena_palloc(ArenaSet *s, size_t n);       /* 全局持久池 */
void *arena_palloc_zero(ArenaSet *s, size_t n);
void *arena_salloc(ArenaSet *s, size_t n);       /* 函数级临时池 */
size_t arena_fn_end(ArenaSet *s);                /* 函数结束：重置临时池，返回回收的存活字节 */
void arena_set_destroy(ArenaSet *s);

#endif
