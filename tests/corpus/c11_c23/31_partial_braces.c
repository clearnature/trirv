/* 初始化列表的部分花括号与扁平填充（C99 6.7.9p20，2026-12-05）。
   规则：带花括号的子列表整体作用于下一个子对象；标量项在聚合体子对象上续填下一个标量
   叶子，填满才前进到下一个子对象。trirv_cc 此前：`int a[2][2] = { {1,2}, 3 }` 空指针
   解引用（rc=139）；`struct Q q = { 1, 2, 3 }`（成员是嵌套结构体）把 2 写进下一个成员、
   丢弃 3（VM 实测 102，应为 123）。运行期与静态期走同一份展开。
   不含 `{ 1, {3,4} }`（标准歧义：clang 与 GCC 结果不同）与多余元素（tri-tcc 拒绝）。 */
struct P { int x, y; };
struct Q { struct P p; int z; };
struct R { struct Q q; int w; };
struct S { int a[3]; int z; };
struct P gq[3] = { {1,2}, 3, 4, {5,6} };
struct Q gg = { 1, 2, 3 };
int main(void) {
    { int a[2][2] = { {1,2}, 3 };        if (a[0][0]!=1||a[0][1]!=2||a[1][0]!=3||a[1][1]!=0) return 1; }
    { int a[2][2][2] = { { {1,2}, {3,4} }, { 5 } };
      if (a[0][1][0]!=3||a[1][0][0]!=5||a[1][0][1]!=0||a[1][1][0]!=0) return 2; }
    { struct Q q = { 1, 2, 3 };          if (q.p.x!=1||q.p.y!=2||q.z!=3) return 3; }
    { struct Q q = { {1}, 3 };           if (q.p.x!=1||q.p.y!=0||q.z!=3) return 4; }
    { struct R r = { 1, 2, 3, 4 };       if (r.q.p.x!=1||r.q.p.y!=2||r.q.z!=3||r.w!=4) return 5; }
    { struct P a[2] = { 1, 2, 3, 4 };    if (a[0].x!=1||a[0].y!=2||a[1].x!=3||a[1].y!=4) return 6; }
    { struct P a[3] = { {1,2}, 3, 4, {5,6} };
      if (a[0].y!=2||a[1].x!=3||a[1].y!=4||a[2].x!=5||a[2].y!=6) return 7; }
    { struct S s = { 1, 2, 3, 4 };       if (s.a[0]!=1||s.a[1]!=2||s.a[2]!=3||s.z!=4) return 8; }
    { struct S s = { {1}, 4 };           if (s.a[0]!=1||s.a[1]!=0||s.a[2]!=0||s.z!=4) return 9; }
    { struct P v = {7,8}; struct Q q = { v, 9 };   if (q.p.x!=7||q.p.y!=8||q.z!=9) return 10; }
    /* 静态期同一份展开 */
    if (gq[0].y!=2||gq[1].x!=3||gq[1].y!=4||gq[2].x!=5||gq[2].y!=6) return 11;
    if (gg.p.x!=1||gg.p.y!=2||gg.z!=3) return 12;
    return 0;
}
