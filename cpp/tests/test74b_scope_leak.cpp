// test74b_scope_leak —— 第一档反例：非块体子句 / for-init 声明不外溢（C++ 法）
int main() {
    for (int i = 0; i < 3; i++) { }
    return i;                   // E0：i 的作用域止于 for
}
