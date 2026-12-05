/* port/stdbool.h —— trirv_cc 最小头（2026-12-05，ADR-45 v2 前置）。
   trirv_cc 始终按 C23 口径：bool / true / false 是语言自带的（bool 即 _Bool，1-tryte 对象，
   赋值/初始化/传参/返回/转换一律归一到 0/1；true/false 是内建宏 1/0）。C23 的 <stdbool.h>
   只剩能力宏，本头与之一致；早于 C23 的写法（bool/true/false 是本头的宏）照样成立。 */
#ifndef __STDBOOL_H
#define __STDBOOL_H
#define __bool_true_false_are_defined 1
#endif
