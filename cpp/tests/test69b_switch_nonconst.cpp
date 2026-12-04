// test69b_switch_nonconst —— 第一档反例：case 标签须整型常量
int main() {
    int k = 3;
    int s = 0;
    switch (s) {
    case k:        // E0：非整型常量表达式
        s += 1;
        break;
    default:
        break;
    }
    return s;
}
