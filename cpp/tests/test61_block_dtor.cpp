// test61_block_dtor —— 0.1.35 块级 RAII 析构粒度
int log_v = 0;
class R {
    int id;
public:
    R(int i) : id(i) { log_v = log_v + id * 10; }
    ~R() { log_v = log_v + id; }
};
int f() {
    { R a(1); }                    // ctor +10，块退出 dtor +1 → 11
    { R b(2); }                    // ctor +20，块退出 dtor +2 → 33
    return log_v;                  // 33
}
int main() {
    int x; x = f();
    return x + log_v;              // 33 + 33 = 66
}
