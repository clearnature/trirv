// test67_incdec —— 2026-12-05 第一档：前缀/后缀 ++/--（局部/成员/指针/表达式内）
class Counter {
    int n;
public:
    Counter() : n(0) {}
    void tick() { ++n; }
    void untick() { n--; }
    int get() const { return n; }
};
int main() {
    int a = 5;
    int b = a++;          // b = 5, a = 6
    int c = ++a;          // c = 7, a = 7
    int d = a--;          // d = 7, a = 6
    int e = --a;          // e = 5, a = 5
    Counter k;
    k.tick(); k.tick(); k.untick();     // n = 1
    int arr_like = 0;
    int i = 0;
    int s = 0;
    while (i++ < 4) s += i;             // i=1,2,3,4 → s = 10
    int* p = &a;
    p++;                                // 指针自增合法（不解引用）
    p--;
    return b * 10000 + c * 1000 + d * 100 + e * 10 + k.get() + s + (p == &a ? 0 : 1);
}
