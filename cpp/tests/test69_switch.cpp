// test69_switch —— 2026-12-05 第一档：switch/case/default（穿透、default 居中、
// 字符标签、常量表达式折叠标签）
char grade(int k) {
    switch (k) {
    case 'A': return 'a';
    case 'B': return 'b';
    default: return '?';
    }
}
int folded(int k) {
    switch (k) {                  // 标签=整型常量表达式（前端折叠；不含位运算）
    case 2 * 3: return 60;        // 6
    case 10 / 3: return 30;       // 3
    case 7 % 5: return 20;        // 2
    case (1 < 2) + 40: return 41; // 41
    case -(-5): return 50;        // 5
    default: return 0;
    }
}
int main() {
    int s = 0;
    for (int k = 0; k < 5; k++) {
        switch (k) {
        case 0: s += 1;          // 穿透到 case 1
        case 1: s += 2; break;
        default: s += 100; break;
        case 4: s += 1000;       // switch 末臂无 break
        }
    }
    // k=0: 3；k=1: 2；k=2: 100；k=3: 100；k=4: 1000 → 1205
    char g = grade('B');         // 'b' = 98
    char h = grade('Z');         // '?' = 63
    int f = folded(6) + folded(3) + folded(2) + folded(41) + folded(5) + folded(9);   // 60+30+20+41+50+0 = 201
    return (s % 256) + g + h + f;
}
