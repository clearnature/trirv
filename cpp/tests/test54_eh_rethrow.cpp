// test54_eh_rethrow —— 0.1.33 T5：异常重抛 + 多层 catch
int f(int k) {
    if (k == 1) { throw 5; }
    if (k == 2) { throw 9; }
    return 0;
}
int main() {
    int t = 0;
    try { f(1); } catch (int e) { t = t + e; }                 // +5
    try {
        try { f(2); } catch (int e) { t = t + e; throw e + 1; } // +9，再抛 10
    } catch (int e) { t = t + e; }                              // +10
    try { f(0); } catch (...) { t = 0; }
    return t;                                                   // 24
}
