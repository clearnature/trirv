// test73b_break_outside —— 第一档反例：break 须在 switch/循环内
int main() {
    int s = 0;
    if (s == 0) break;      // E0：不在 switch/循环内
    return s;
}
