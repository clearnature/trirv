/* 块内类型定义（无声明符）+ 不同函数同名标签 + 布局相同可共用 */
struct S { int a; };
void f(void) { struct L { int x; }; struct L l; l.x = 1; }
void g(void) { struct L { int y; }; struct L l; l.y = 2; }
int main(void) {
    struct S { int b; };                   /* 块内遮蔽文件作用域标签（不同类型） */
    union U { int i; char c[4]; };
    enum E { A = 2, B };
    struct S s; union U u;
    s.b = 5; u.i = 0; u.c[0] = 6;
    f(); g();
    if (s.b != 5 || u.c[0] != 6 || A + B != 5) return 1;
    { struct S; }                          /* 块内前向声明 */
    return 0;
}
