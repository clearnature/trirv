// test50_default_methods —— 0.1.33 T5：默认实参（方法重载 + 全默认 ctor）
class Calc {
    int base;
public:
    Calc(int b = 3) : base(b) {}
    int add1(int a) { return base + a; }
    int add2(int a, int b = 10) { return base + a + b; }
    int add3(int a, int b = 4, int c = 5) { return base + a + b + c; }
};
int main() {
    Calc c;                       // base=3
    int r; r = c.add1(2);         // 5
    int s; s = c.add2(2);         // 15
    int t; t = c.add2(2, 20);     // 25
    int u; u = c.add3(1);         // 13
    int v; v = c.add3(1, 2);      // 11
    return r + s + t + u + v;     // 69
}
