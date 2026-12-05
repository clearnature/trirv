/* 花括号里的取地址：初始化列表 { &x } 与复合字面量 (T){ &x } 必须让 x 落栈。
   trirv_cc 的 collect_decls 此前不扫初始化列表 / 复合字面量 → x 留在寄存器 →
   "address of register-allocated local"（诚实拒绝，但合法程序编不了）。 */
struct S { int *p; int n; };
static int deref(int *p) { return *p; }
int main(void) {
    int g = 5;
    { struct S s = { &g, 1 }; if (*s.p != 5 || s.n != 1) return 1; }
    { int *q[2] = { &g, 0 }; if (*q[0] != 5 || q[1] != 0) return 2; }
    { struct S s = (struct S){ &g, 2 }; if (*s.p != 5 || s.n != 2) return 3; }
    { int *p = (int *){ &g }; if (*p != 5) return 4; }
    { int *p = (int *){ &g }; *p = 6; if (g != 6) return 5; }
    { int a[3] = { 1, 2, 3 }; int *pa[2] = { &a[0], &a[2] }; if (*pa[0] + *pa[1] != 4) return 6; }
    { int t = 7; struct S s = { &t, 0 }; if (deref((int *){ &t }) + s.n != 7) return 7; }
    return 0;
}
