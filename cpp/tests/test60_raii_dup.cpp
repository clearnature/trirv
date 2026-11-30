// test60_raii_dup —— 0.1.34 T5+：兄弟作用域同名 RAII 对象
// 0.1.35 起块级 dtor：每个 r 在自己的块退出时析构。
int log_v = 0;
class R {
    int id;
public:
    R(int i) : id(i) { log_v = log_v + id * 10; }
    ~R() { log_v = log_v + id; }
};
int f() {
    { R r(1); }                    // ctor +10，块退出 dtor +1 → 11
    { R r(2); }                    // ctor +20，块退出 dtor +2 → 33
    return 0;
}
int main() {
    int x; x = f();                // log=33
    return x + log_v;              // 33
}
