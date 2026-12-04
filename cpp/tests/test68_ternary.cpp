// test68_ternary —— 2026-12-05 第一档：三目运算符（算术型提升 / 同型指针 / 嵌套）
class C {
    int n;
public:
    C(int x) : n(x) {}
    int pick(bool hi) const { return hi ? n + 1 : n - 1; }   // const 方法内读成员
};
int sign(int v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }       // 嵌套三目
int main() {
    int x = 7;
    int* p = &x;
    int* q = 0;
    int y = 5;
    int* r = (x == 7) ? p : q;          // 同型指针
    int v = (x > 0) ? 2 : 3;
    int w = sign(-9) * 10 + sign(0) + sign(4) * 100;   // -10 + 0 + 100 = 90
    C c(10);
    int m = c.pick(true) * 100 + c.pick(false);        // 1100 + 9
    return v * 10000 + w * 10 + m + (r == p ? 1 : 0) + (*r == 7 ? 0 : 5);
}
