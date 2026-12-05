/* tri-tcc 转发头：tinycc/include 自带的 stdckdint.h 走 __builtin_*_overflow → __tcc_*_overflow
 * （libtcc1，64 位二进制模型），在 45-trit 目标上语义不对。本目录在 -I 序列里排在
 * tinycc/include 之前，把 <stdckdint.h> 引到三列共用的可移植实现上。 */
#ifndef PORT_TCC_STDCKDINT_H
#define PORT_TCC_STDCKDINT_H
#include "port/stdckdint.h"
#endif
