// test59_class_byvalue —— 0.1.33 T5：类按值传参/返回（sret）与方法
class P {
    int x;
    int y;
public:
    P(int a, int b) : x(a), y(b) {}
    int sum() { return x + y; }
};
P make(int a) {
    P p(a, a + 1);
    return p;                      // sret 返回
}
int take(P p) {
    return p.sum();                // 按值传参（本地副本）
}
int main() {
    P q = make(3);                 // (3,4) sum=7
    return take(q) * 10 + q.sum(); // 77
}
