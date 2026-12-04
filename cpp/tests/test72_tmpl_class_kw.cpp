// test72_tmpl_class_kw —— 2026-12-05 第一档：template<class T> 与 typename 等价别名
template<class T>
T pick(T a, T b, bool first) { return first ? a : b; }
template<typename T>
T twice(T v) { return v + v; }
template<class T, class U>
T combine(T a, U b) { return a + b; }
int main() {
    int m = pick<int>(3, 9, true);
    int n = pick<int>(3, 9, false);
    int t = twice<int>(21);
    int c = combine<int, int>(40, 2);
    return m * 1000 + n * 100 + t + c;   // 3000 + 900 + 42 + 42 = 3984 → 3984 % 256 = 128
}
