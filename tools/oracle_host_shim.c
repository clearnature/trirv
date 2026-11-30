/* strict oracle 宿主 shim：generated C / 原 C++ 的 __tri_new/__tri_delete。
 * 只用于 clang 语义 oracle，不进入 TriRV 目标链。 */
#ifdef __cplusplus
extern "C" {
#endif
void *__tri_new(int n);
void __tri_delete(void *p);
#ifdef __cplusplus
}
#endif

#include <stdlib.h>

void *__tri_new(int n) { return malloc((size_t)n); }
void __tri_delete(void *p) { free(p); }
