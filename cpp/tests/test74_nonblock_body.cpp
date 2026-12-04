// test74_nonblock_body —— 2026-12-05 根修回归：非块体 if/else/循环体一律包 C 块。
// 此前"无 dtor 才不包"把多条 C 语句（ctor 声明+调用 / 调用初始化 / return 临时+析构）
// 直接拼在无花括号的 if 后，跳转变无条件或产生非法 C。
class Box {
public:
    int v;
    Box(int x) : v(x) {}
};
int twice(int x) { return x * 2; }
int log_v = 0;
class A {
    int v;
public:
    A(int x) : v(x) {}
    ~A() { log_v = log_v * 10 + v; }
};
int early() {
    for (int i = 0; i < 3; i++) { A a(i); if (i == 1) return i * 7; }   // return 穿过块级 dtor
    return 0;
}
int main() {
    int s = 0;
    for (int i = 0; i < 5; i++)
        if (i % 2 == 0) Box b(i * 3);          // 声明语句作 if 体（C++ 法）
        else s += 100;                         // s += 300
    for (int i = 0; i < 4; i++)
        if (i > 1) int y = twice(i);           // 调用初始化声明作 if 体
        else s += 1;                           // s += 2
    int r = 0;
    for (int a = 0; a < 2; a++)
        for (int b = 0; b < 2; b++)
            if (a) if (b) r += 1000; else r += 100; else if (b) r += 10; else r += 1;
                                 // 1111
    int e = early();           // 7；log: ~1 ~0 → 10
    return ((s + r % 256) % 256) + e + log_v;   // (302 + 87) % 256 = 133；+7 +10 = 150
}
