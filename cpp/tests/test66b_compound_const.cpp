// test66b_compound_const —— 第一档反例：const 对象不可复合赋值
int main() {
    const int k = 4;
    k *= 2;                                   // K3：const 对象不可赋值
    return k;
}
