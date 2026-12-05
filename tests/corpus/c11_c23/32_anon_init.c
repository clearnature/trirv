/* 匿名 struct/union 成员的初始化（C11 6.7.9；2026-12-05）：匿名聚合体整体算一个初始化槽——
   匿名 union 只吃一个初始化式（落首成员），匿名 struct 按嵌套结构体的规则续填。
   trirv_cc 把匿名成员的内部成员注入外层表，此前无从分辨分组：`{1, 2, 3, {4, 5}}` 在静态期
   被拒（"聚合初始化的目标不是数组/结构体"），在运行期把 {4,5} 喂给了同组的第二个成员。 */
struct S1 { int a; int b; };
struct S2 { int a; int b; union { int c; int d; }; struct S1 s; };
struct S3 { int a; struct { int x; int y; }; union { int c; long long d; }; };
struct S2 v = { 1, 2, 3, { 4, 5 } };
struct S3 g = { 1, 2, 3, 4 };
struct S3 h = { .a = 9, .x = 7 };
int main(void) {
    if (v.a != 1 || v.b != 2 || v.c != 3 || v.d != 3 || v.s.a != 4 || v.s.b != 5) return 1;
    { struct S2 w = { 1, 2, 3, { 4, 5 } };
      if (w.c != 3 || w.s.a != 4) return 2;
      w.d = 9; if (w.c != 9) return 3; }
    { struct S2 w = { 1, 2, { 3 }, { 4, 5 } }; if (w.c != 3 || w.s.b != 5) return 4; }
    { struct S3 w = { 1, 2, 3, 4 }; if (w.x != 2 || w.y != 3 || w.d != 4) return 5; }
    if (g.a != 1 || g.x != 2 || g.y != 3 || g.c != 4) return 6;
    if (h.a != 9 || h.x != 7 || h.y != 0 || h.d != 0) return 7;
    return 0;
}
