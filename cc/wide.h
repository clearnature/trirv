/* wide.h —— 编译器内部的宽整数容器（45 trit 目标字的宿主/guest 两列同源）。
 * 宿主：128 位扩展（实现标准锁红线③在册的两行，只减不增）；
 * guest：long（trirv_cc 目标侧的宽整数表示）。
 * M3-06：从 cc.c 抽出，供 hir.c 独立编译使用。 */
#ifndef TRIRV_WIDE_H
#define TRIRV_WIDE_H

#ifdef __TRIRV__
typedef long tri_wide;
/* guest 的 45-trit 无符号容器：max = 3^45-1（全 trit 2）。
 * 3^45 本身在 long 里会回绕成 0，故字面量溢出必须在累加前判。 */
typedef unsigned long tri_uw;
#define TRI_UMAX ((tri_uw)-1)
#else
typedef __int128 tri_wide;
typedef unsigned __int128 tri_uw;
#endif

#endif /* TRIRV_WIDE_H */
