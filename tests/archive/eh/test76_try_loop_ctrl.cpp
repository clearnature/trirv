// test76_try_loop_ctrl —— 2026-12-05 第一档：try 块内的 continue/break；switch 臂内 try/catch
int main() {
    int i = 0;
    int s = 0;
    while (i < 5) {
        i++;
        try {
            if (i == 2) continue;
            if (i == 4) break;
            s += i;                 // 1 + 3 = 4
        } catch (int e) { s += 100; }
    }
    int t = 0;
    for (int k = 0; k < 3; k++) {
        switch (k) {
        case 0:
            try { throw 5; } catch (int e) { t += e; }
            break;
        case 1: t += 50; break;
        default: t += 500;
        }
    }
    return s * 1000 + t;            // 4000 + 555 = 4555 → 4555 % 256 = 203
}
