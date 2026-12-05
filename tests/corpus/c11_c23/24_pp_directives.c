/* C23 预处理指令：#elifdef / #elifndef / __VA_OPT__ / #line / 宏展开的 #include；
 * #error 与 #warning（#error 只能出现在非活动分支） */
#include "pp_c23_inc_body.h"
#include PP_HDR
#define HAVE_A 1
#ifdef HAVE_B
#define R1 9
#elifdef HAVE_A
#define R1 7
#else
#define R1 8
#endif
#ifdef HAVE_B
#define R2 9
#elifndef HAVE_C
#define R2 7
#else
#define R2 8
#endif
#if 0
#error must not fire
#endif
#warning "just a warning"
#line 500
#define JOIN(a, ...) a __VA_OPT__(+) __VA_ARGS__
int main(void) {
    if (R1 != 7 || R2 != 7) return 1;
    if (JOIN(1) != 1 || JOIN(1, 2) != 3 || JOIN(1, 2 + 3) != 6) return 2;
    return PP_INC_VAL;
}
