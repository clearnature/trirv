// test69e_switch_decl —— 第一档反例：switch 体内直接声明须置于块中
// （C++ 法：跨 case 标签跳过带初始化的声明 = ill-formed）
int main() {
    int s = 0;
    switch (s) {
    case 1:
        int x = 5;        // E0：声明须置于块中（应写 case 1: { int x = 5; ... }）
        s += x;
        break;
    default:
        break;
    }
    return s;
}
