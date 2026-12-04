// test69d_switch_two_default —— 第一档反例：至多一个 default
int main() {
    int s = 0;
    switch (s) {
    default:
        s += 1;
        break;
    case 1:
        s += 2;
        break;
    default:       // E0：重复 default
        s += 4;
        break;
    }
    return s;
}
