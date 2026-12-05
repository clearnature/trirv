/* 宿主构建列的转发头。本目录只放这一个文件，各宿主构建点统一 -I cpp/c/port_host
 * （tests/_build_cache.py 的 HOST_STDCKDINT_INC），让宿主产物用的是与 guest 两列相同的那份实现——
 * cpp/c/port/stdckdint.h（三列同源；tri-tcc 列的同类入口是 cpp/c/port_tcc/stdckdint.h）。
 * 没有这个入口时，自带 <stdckdint.h> 的宿主工具链（Apple clang 21：走 __builtin_*_overflow）会被静默用上。
 * 不直接 -I cpp/c/port：那会把 guest 的 <stdio.h> <string.h> 排到宿主 SDK 前面。 */
#ifndef PORT_HOST_STDCKDINT_H
#define PORT_HOST_STDCKDINT_H
#include "../port/stdckdint.h"
#endif
