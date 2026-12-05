/* 结构体类型的成员/元素由「表达式」初始化 = 从源地址整块拷入（C99 6.7.8p13），
   不是把源地址存进第一个成员。trirv_cc 此前只对顶层 `struct S b = a;` 做拷贝，
   成员/元素位置走标量 store —— 静默错编（实测 q = 262162 0 3）。 */
struct P { int x, y; };
struct Q { struct P p; int z; };
static struct P mk(int a, int b) { struct P t; t.x = a; t.y = b; return t; }
int main(void) {
    struct P p = { 1, 2 };
    { struct Q q = { p, 3 };                 if (q.p.x != 1 || q.p.y != 2 || q.z != 3) return 1; }
    { struct Q q = { mk(4, 5), 6 };           if (q.p.x != 4 || q.p.y != 5 || q.z != 6) return 2; }
    { struct P a[2] = { p, p };               if (a[0].x != 1 || a[0].y != 2 || a[1].x != 1 || a[1].y != 2) return 3; }
    /* 嵌套复合字面量：聚合体的初始化式里再有聚合体复合字面量 */
    { struct Q q = { (struct P){ 7, 8 }, 9 }; if (q.p.x != 7 || q.p.y != 8 || q.z != 9) return 4; }
    { struct Q q = (struct Q){ (struct P){ 10, 11 }, 12 }; if (q.p.x != 10 || q.p.y != 11 || q.z != 12) return 5; }
    { struct Q q = (struct Q){ p, 13 };       if (q.p.x != 1 || q.p.y != 2 || q.z != 13) return 6; }
    { struct P *a = (struct P[2]){ p, (struct P){ 14, 15 } };
      if (a[0].y != 2 || a[1].x != 14 || a[1].y != 15) return 7; }
    /* 源不被改写：拷贝之后改 p，不影响已初始化的成员 */
    { struct Q q = { p, 0 }; p.x = 99; if (q.p.x != 1) return 8; }
    return 0;
}
