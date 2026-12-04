// test71_bool_literal —— 2026-12-05 第一档：true/false 字面量（局部/实参/三目/比较）
bool both(bool p, bool q) { return p && q; }
bool neither(bool p, bool q) { return !(p || q); }
int count(bool flag) { return flag ? 1 : 0; }
int main() {
    bool t = true;
    bool f = false;
    int n = 0;
    while (f) n += 1000;             // 不进循环
    for (int i = 0; i < 3; i++) { if (i == 1) continue; n += 1; }   // n = 2
    n += count(t) + count(f);        // +1
    n += both(t, true) ? 10 : 20;    // +10
    n += neither(false, false) ? 100 : 200;   // +100
    n += (t == true) + (f == false) + (t != f);   // +3
    n += true ? 2 : 0;             // +2
    return n;                        // 118
}
