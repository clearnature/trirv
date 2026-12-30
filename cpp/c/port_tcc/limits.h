/* guest limits.h（binary_c profile）。TCC 源码用 LLONG_MAX 等宏；
 * 宿主构建时这些来自系统 <limits.h>，guest 构建需要显式提供。 */
#ifndef PORT_TCC_LIMITS_H
#define PORT_TCC_LIMITS_H
#define CHAR_BIT 8
#define SCHAR_MIN (-128)
#define SCHAR_MAX 127
#define UCHAR_MAX 255
#define SHRT_MIN (-32768)
#define SHRT_MAX 32767
#define USHRT_MAX 65535
#define INT_MIN (-2147483647 - 1)
#define INT_MAX 2147483647
#define UINT_MAX 4294967295U
#define LONG_MIN (-6078832729528464400)   /* 3 补码下限 */
#define LONG_MAX 6078832729528464400   /* 3^39−1：40-trit LONG 上限（ADR-01 v2） */
#define ULONG_MAX 18446744073709551615ULL
#define LLONG_MIN (-6078832729528464400)
#define LLONG_MAX 6078832729528464400   /* 3^39−1：40-trit LLONG 上限 */
#define ULLONG_MAX 12157665459056928800   /* 3^40−1 */
#endif
