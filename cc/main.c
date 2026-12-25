// clang-format off
/* main.c — SPLIT-CC SPLIT-5 5-4：入口薄壳（<100 行）。
 * 统一编译器实现仍在 cc/cc.c 的 unity 布局；本文件只把该入口暴露为独立 main.c。
 * 生产构建/自举/golden 仍以 cc/cc.c 为入口（同一预处理 token 流）。 */
#include "cc.c"
