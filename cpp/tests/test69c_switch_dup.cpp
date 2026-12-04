// test69c_switch_dup —— 第一档反例：case 值重复（常量表达式折叠后比较）
int main() {
    int s = 0;
    switch (s) {
    case 1 + 2:
        s += 1;
        break;
    case 3:        // E0：与 case 1 + 2 折叠值重复
        s += 2;
        break;
    }
    return s;
}
