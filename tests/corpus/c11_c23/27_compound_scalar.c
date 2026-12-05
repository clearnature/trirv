/* 标量复合字面量 (T){v} 与「花括号包着标量」的初始化项（C99 6.5.2.5 / 6.7.8）。
   trirv_cc 此前把标量类型 + 列表送进聚合体的缓冲路径，gen_init_at ↔
   gen_init_list_node 互递归到栈溢出（rc=139）。值语境走标量求值路径，
   取地址时对象才落帧内缓冲。期望值全部与 45-trit 目标无关。 */
struct P { int x, y; };
static int add3(int a, int b, int c) { return a + b + c; }
static int seven(void) { return (int){7}; }
int main(void) {
    int s = (int){7};
    if (s != 7) return 1;
    if ((int){5} + 1 != 6) return 2;
    /* 嵌套：复合字面量的初始化式里再有复合字面量；花括号可再包一层 */
    if ((int){(int){7} + 1} != 8) return 3;
    if ((int){{7}} != 7) return 4;
    /* 作实参、作返回值；同一节点在循环里反复求值 */
    if (add3((int){3}, (int){4}, (int){5}) != 12) return 5;
    if (seven() != 7) return 6;
    { int t = 0; for (int i = 0; i < 3; i++) t += (int){i}; if (t != 3) return 7; }
    /* 取地址：对象真的存在，可写 */
    { int *p = &(int){7}; if (*p != 7) return 8; *p = 8; if (*p != 8) return 9; }
    /* 聚合体里包着标量的花括号 */
    { struct P p = (struct P){ (int){1} + 1, {2} }; if (p.x != 2 || p.y != 2) return 10; }
    { int a[2] = {{3}, {4}}; if (a[0] != 3 || a[1] != 4) return 11; }
    { struct P q = { {3}, {4} }; if (q.x != 3 || q.y != 4) return 12; }
    /* 被取地址的标量用花括号初始化（走栈槽的声明路径） */
    { int v = {7}; int *pv = &v; if (*pv != 7) return 13; }
    /* 转换：复合字面量的值 = 初始化式转换到 T，与 (T) 强制同一结果 */
    if ((char){300} != (char)300) return 14;
    if ((short){-5} != (short)-5) return 15;
    /* 指针类型（空指针字面量；取局部变量地址的形态见 28） */
    { int *p = (int *){0}; if (p != 0) return 16; }
    return 0;
}
