/* 块作用域 typedef：别名/数组/函数指针/遮蔽/出块不可见 */
typedef int T;
int inc(int x) { return x + 1; }
int main(void) {
    T a = 1;
    { typedef char T; T c = 2;
      if (sizeof(T) != 1) return 1;
      typedef int A3[3]; A3 v; v[0] = 1; v[1] = 2; v[2] = 3;
      if (sizeof(v) / sizeof(v[0]) != 3 || v[0] + v[1] + v[2] != 6) return 2;
      typedef int (*F)(int); F f = inc; if (f(4) != 5) return 3;
      typedef struct { int x, y; } P; P p; p.x = 3; p.y = 4;
      if (p.x + p.y != 7) return 4;
      typedef struct N { int v; struct N *next; } N;
      N n1, n2; n1.v = 5; n2.v = 6; n1.next = &n2; if (n1.next->v != 6) return 5;
      typedef T CT; CT cc = 9; if (cc != 9) return 6; }   /* 块内 T 仍是 char */
    T b = 8;
    return a + b;
}
