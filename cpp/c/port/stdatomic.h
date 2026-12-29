/* port/stdatomic.h —— trirv_cc 最小头（M6 第一刀，2026-12-29）。
 * 单核 VM 语义锚：所有 memory_order 归一 seq_cst（C11 7.17.3 的 order 在单核上
 * 无可观察差异；consume→acquire 降级照抄 GCC/LLVM——order 实参收下即弃）。
 * 全部读改写映射 ISA A 扩展：load/store=强制访存 LW/SW；exchange=AMOSWAP；
 * fetch_add/sub/and/or/xor=AMOADD/AMOAND/AMOOR/AMOXOR；
 * compare_exchange 与 fetch_mul 系（无 AMO 对应）= LRW/SCW 保留集循环（编译器
 * __atomic_* 内置展开，见 be_cg_eval.c；SC 0=成功）。本 ABI 全字标量 9-tryte
 * 单字访存，硬件天然 lock-free（ATOMIC_*_LOCK_FREE=2）。
 * 已测：tests/atomic_e2e.py（M6 第一刀）。
 */
#ifndef __STDATOMIC_H
#define __STDATOMIC_H

/* C11 7.17.1：atomic_flag 初始化（静态期可用）；C23 弃用但保留兼容 */
#define ATOMIC_FLAG_INIT { 0 }
#define ATOMIC_VAR_INIT(v) (v)

/* C11 7.17.3：memory_order——枚举值照抄标准（序数有 ABI 含义，不因单核省略） */
enum memory_order {
    memory_order_relaxed = 0,
    memory_order_consume = 1,      /* 降级为 acquire（GCC/LLVM 同判例） */
    memory_order_acquire = 2,
    memory_order_release = 3,
    memory_order_acq_rel = 4,
    memory_order_seq_cst = 5
};
typedef enum memory_order memory_order;

/* C11 7.17.2：lock-free 属性——本 ABI 标量原子全部单字 AMO/LRW-SC 硬件原生 */
#define ATOMIC_BOOL_LOCK_FREE 2
#define ATOMIC_CHAR_LOCK_FREE 2
#define ATOMIC_CHAR16_T_LOCK_FREE 2
#define ATOMIC_CHAR32_T_LOCK_FREE 2
#define ATOMIC_WCHAR_T_LOCK_FREE 2
#define ATOMIC_SHORT_LOCK_FREE 2
#define ATOMIC_INT_LOCK_FREE 2
#define ATOMIC_LONG_LOCK_FREE 2
#define ATOMIC_LLONG_LOCK_FREE 2
#define ATOMIC_POINTER_LOCK_FREE 2

/* C11 7.17.5：typedefs——本 ABI 各整型同宽（9-tryte），类型区分在类型标识层 */
typedef _Atomic _Bool atomic_bool;
typedef _Atomic char atomic_char;
typedef _Atomic signed char atomic_schar;
typedef _Atomic unsigned char atomic_uchar;
typedef _Atomic short atomic_short;
typedef _Atomic unsigned short atomic_ushort;
typedef _Atomic int atomic_int;
typedef _Atomic unsigned int atomic_uint;
typedef _Atomic long atomic_long;
typedef _Atomic unsigned long atomic_ulong;
typedef _Atomic long long atomic_llong;
typedef _Atomic unsigned long long atomic_ullong;
typedef _Atomic unsigned short atomic_char16_t;   /* C23 6.2.5p2：char16_t=u16 */
typedef _Atomic unsigned int atomic_char32_t;     /* C23：char32_t=u32 */
typedef _Atomic size_t atomic_size_t;
typedef _Atomic ptrdiff_t atomic_ptrdiff_t;
typedef _Atomic intptr_t atomic_intptr_t;
typedef _Atomic uintptr_t atomic_uintptr_t;
typedef _Atomic long long atomic_intmax_t;
typedef _Atomic unsigned long long atomic_uintmax_t;

/* C11 7.17.2.2：atomic_flag（唯一要求必须 lock-free 的对象） */
struct atomic_flag { atomic_bool _Value; };
typedef struct atomic_flag atomic_flag;

/* C11 7.17.7：操作——宏直映射 __atomic_* 内置（编译器按指针类型分派
 * load/store 宽度；order 实参按上文语义收下即弃）。 */
#define atomic_init(p, v) (*(p) = (v))
#define atomic_is_lock_free(p) (1)

#define atomic_load(p) __atomic_load_n((p), 5)
#define atomic_load_explicit(p, o) __atomic_load_n((p), (o))
#define atomic_store(p, v) __atomic_store_n((p), (v), 5)
#define atomic_store_explicit(p, v, o) __atomic_store_n((p), (v), (o))

#define atomic_exchange(p, v) __atomic_exchange_n((p), (v), 5)
#define atomic_exchange_explicit(p, v, o) __atomic_exchange_n((p), (v), (o))
#define atomic_compare_exchange(p, pe, d) \
    __atomic_compare_exchange_n((p), (pe), (d), 0, 5, 5)
#define atomic_compare_exchange_strong(p, pe, d) \
    __atomic_compare_exchange_n((p), (pe), (d), 0, 5, 5)
#define atomic_compare_exchange_strong_explicit(p, pe, d, so, fo) \
    __atomic_compare_exchange_n((p), (pe), (d), 0, (so), (fo))
#define atomic_compare_exchange_weak(p, pe, d) \
    __atomic_compare_exchange_n((p), (pe), (d), 1, 5, 5)
#define atomic_compare_exchange_weak_explicit(p, pe, d, so, fo) \
    __atomic_compare_exchange_n((p), (pe), (d), 1, (so), (fo))

#define atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), 5)
#define atomic_fetch_sub(p, v) __atomic_fetch_sub((p), (v), 5)
#define atomic_fetch_and(p, v) __atomic_fetch_and((p), (v), 5)
#define atomic_fetch_or(p, v) __atomic_fetch_or((p), (v), 5)
#define atomic_fetch_xor(p, v) __atomic_fetch_xor((p), (v), 5)
#define atomic_fetch_add_explicit(p, v, o) __atomic_fetch_add((p), (v), (o))
#define atomic_fetch_sub_explicit(p, v, o) __atomic_fetch_sub((p), (v), (o))
#define atomic_fetch_and_explicit(p, v, o) __atomic_fetch_and((p), (v), (o))
#define atomic_fetch_or_explicit(p, v, o) __atomic_fetch_or((p), (v), (o))
#define atomic_fetch_xor_explicit(p, v, o) __atomic_fetch_xor((p), (v), (o))

/* atomic_fetch_mul 等：C11 无此标准函数（乘法无 AMO），编译器 LRW/SCW 回退
 * 只服务 op= 复合赋值形式；头文件不提供非标准乘法函数（不私加 API）。 */

/* C11 7.17.8：flag 操作 */
#define atomic_flag_test_and_set(p) \
    __atomic_test_and_set(&(p)->_Value, 5)
#define atomic_flag_test_and_set_explicit(p, o) \
    __atomic_test_and_set(&(p)->_Value, (o))
#define atomic_flag_clear(p) __atomic_store_n(&(p)->_Value, 0, 5)
#define atomic_flag_clear_explicit(p, o) __atomic_store_n(&(p)->_Value, 0, (o))

/* C11 7.17.4：栅栏——单核 VM 上无跨核可见性语义；诚实 no-op（绝不装作有屏障）。
 * 若未来多核共享内存（AMP）需要真栅栏，此处换 FENCE 指令——ISA 已冻结 FENCE。 */
#define atomic_thread_fence(order) ((void)0)
#define atomic_signal_fence(order) ((void)0)

#endif
