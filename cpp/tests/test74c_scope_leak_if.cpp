// test74c_scope_leak_if —— 第一档反例：非块体 if 子句里声明的名字止于该子句
int main() {
    if (1) int x = 1;
    return x;                   // E0：x 不可见
}
