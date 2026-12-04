// test75_switch_raii —— 2026-12-05 第一档：switch 臂内块级 RAII + break（析构恰一次）
int log_v = 0;
class A {
    int v;
public:
    A(int x) : v(x) {}
    ~A() { log_v = log_v * 100 + v; }
};
int main() {
    int s = 0;
    for (int k = 0; k < 3; k++) {
        switch (k) {
        case 0: { A a(10); s += 1; break; }                                   // ~10
        case 1: { A a(11); if (s == 1) { s += 10; break; } A b(12); s += 100; break; }   // ~12 ~11
        default: { A a(13); s += 1000; }                                      // ~13（无 break，自然落出）
        }
        s += 5;
    }
    // s = (1+5) + (106+5) + 1000+5 = 1122；log = 10 → 101211 → 10121113
    return (s + log_v) % 256;                  // 10122239 % 256 = 111
}
