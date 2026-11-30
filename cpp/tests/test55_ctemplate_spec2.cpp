// test55_ctemplate_spec2 —— 0.1.33 T5：类模板默认参数 + 全特化（方法体覆盖）
template<typename T, typename U = int>
class Pair2 {
    T a;
    U b;
public:
    Pair2(T x, U y) : a(x), b(y) {}
    int sum() { return a + b; }
};
template<>
class Pair2<char, char> {
public:
    Pair2(char x, char y) {}
    int sum() { return 16; }       // 特化体，覆盖主模板
};
int main() {
    Pair2<int> p(3, 4);            // U 缺省 int → 7
    Pair2<char, char> q(5, 6);     // 特化 → 16
    return p.sum() * 10 + q.sum(); // 86
}
