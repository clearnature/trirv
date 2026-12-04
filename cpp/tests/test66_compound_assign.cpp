// test66_compound_assign —— 2026-12-05 第一档：复合赋值（+= -= *= /= %=）透传 C，
// 左值单次求值（C++ 法：复合赋值的 E1/E2 求值序未指定——左右操作数不得都带副作用，
// 否则 UB；本用例每个复合赋值至多一侧带调用）
int log_v = 0;
int x = 1;
int* getp() { log_v = log_v * 10 + 1; return &x; }   // 调用可观测
int f(int v) { log_v = log_v * 10 + 2; return v; }
int bump(int& k) { k = k + 1; return k; }
int main() {
    int r = *getp() += 5;          // 左值带调用（下标/解引用只求一次），右值纯：x = 6；log: 1
    int q = x += f(10);            // 右值带调用：x = 16；log: 12
    int tail = log_v % 10;         // 2
    int i = 6;
    i -= 2;                        // 4
    i *= 5;                        // 20
    i /= 3;                        // 6
    i %= 4;                        // 2
    int k = 0;
    int s = bump(k);               // bump: k=1 → s=1
    s += (k += 10);                // k += 10 → 11；s = 12（两条语句定序）
    int* p = &x;
    p += 3;                        // 指针 ± 整型
    p -= 3;
    int t = (p == &x) ? 100 : 200;
    return r * 1000 + q * 100 + tail * 10 + i + s + k + t;
}
