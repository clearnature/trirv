// test73_loop_ctrl —— 2026-12-05 第一档：break/continue（循环 dtor、嵌套循环、switch 内 continue）
int log_v = 0;
class A {
    int v;
public:
    A(int x) : v(x) {}
    ~A() { log_v = log_v * 10 + v; }
};
int main() {
    int s = 0;
    for (int i = 0; i < 6; i++) {
        A a(i);                       // continue/break 都须析构
        if (i == 2) continue;
        if (i == 4) break;
        s += i;                       // 0 + 1 + 3 = 4
    }                                 // log: ~0 ~1 ~2 ~3 ~4 → 1234
    int t = 0;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 10; j++) {
            if (j == 2) break;        // 只断内层
            t += 1;
        }
        switch (i) {
        case 1:
        case 3: continue;             // 作用于外层 for
        default: break;               // 只断 switch
        }
        t += 10;
    }                                 // 每轮内层 2；i=0,2 各 +10 → 8 + 20 = 28
    int w = 0;
    int k = 0;
    while (1) { if (++k == 7) break; w += k; }   // w = 1+…+6 = 21
    return (s * 1000 + log_v) % 256 + t + w;      // 5234 % 256 = 114；+28 +21 = 163
}
