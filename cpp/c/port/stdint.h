/* port/stdint.h —— trirv_cc 自举最小整数类型（0.1.18/0.1.20）。
 * TriRV 字宽 45-trit：int/unsigned = 9 tryte；32/64 位类型同为 45-trit 容器
 * （uint64_t 不提供 64 位环绕语义——仅用于源级类型拼写；L3 面若需
 * 真 64 位运算须用 bignum_tri，届时另立版本）。 */
#ifndef PORT_STDINT_H
#define PORT_STDINT_H
typedef int int8_t;
typedef int int16_t;
typedef int int32_t;
typedef int int64_t;
typedef unsigned uint8_t;
typedef unsigned uint16_t;
typedef unsigned uint32_t;
typedef unsigned uint64_t;
typedef int intptr_t;
typedef unsigned uintptr_t;
#define INT32_MAX 1073741823
#define UINT32_MAX 2147483646u
#endif
