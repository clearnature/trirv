/* _Bool / bool：转到布尔一律归一到 0/1（C99 6.3.1.2）——初始化、赋值、成员、数组、传参、
   返回、强制转换、自增/复合赋值、全局初值。trirv_cc 此前把 bool 当成预处理宏 → int
   （`bool b = 5;` 得 5），也不认 _Bool 关键字；tri-tcc 一直正确。期望值不读 sizeof，与目标无关。 */
#include <stdbool.h>
struct S { bool a; int b; _Bool c; };
bool g = 5;
_Bool a[3] = { 0, 5, 1 };
static bool f(int v){ return v; }
static int p(bool b){ return b; }
int main(void) {
    bool b = 5, c = 0;
    if (b != 1) return 1;
    c = 7; if (c != 1) return 2;
    { int *q = 0; bool d = q; q = &b; bool e = q; if (d != 0 || e != 1) return 3; }
    { struct S s; s.a = 9; s.b = 0; s.c = 0; if (s.a != 1 || s.c != 0) return 4; }
    if (f(5) != 1 || p(7) != 1) return 5;
    if (g != 1 || a[1] != 1) return 6;
    if ((_Bool)7 != 1 || (bool)0 != 0) return 7;
    { _Bool x = 0; x++; int y = x * 10; ++x; if (y + x != 11) return 8; }
    { _Bool x = 2; x += 3; if (x != 1) return 9; }
    { bool z = false; if ((b && !z) != 1 || (z || b) != 1 || (z == false) + (b == true) != 2) return 10; }
    return 0;
}
