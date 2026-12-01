/* guest stdint：默认沿用 trirv_cc 的 45-trit 口径。
 * binary_c profile（__TRIRV_BINARY__）给出真正二进制宽度的类型，供
 * tri-tcc 自编译使用（TCC 源码依赖 64-bit 环绕与位运算）。 */
#ifdef __TRIRV_BINARY__
#ifndef PORT_TCC_BINARY_STDINT_H
#define PORT_TCC_BINARY_STDINT_H
typedef signed char int8_t;
typedef int int16_t;
typedef int int32_t;
typedef long long int64_t;
typedef unsigned char uint8_t;
typedef unsigned int uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
typedef long long intptr_t;
typedef unsigned long long uintptr_t;
typedef long long intmax_t;
typedef unsigned long long uintmax_t;
#define INT8_MIN (-128)
#define INT8_MAX 127
#define UINT8_MAX 255u
#define INT16_MIN (-32768)
#define INT16_MAX 32767
#define UINT16_MAX 65535u
#define INT32_MIN (-2147483647 - 1)
#define INT32_MAX 2147483647
#define UINT32_MAX 4294967295u
#define INT64_MIN (-9223372036854775807LL - 1)
#define INT64_MAX 9223372036854775807LL
#define UINT64_MAX 18446744073709551615ULL
#endif
#else
#include "port/stdint.h"
#endif
