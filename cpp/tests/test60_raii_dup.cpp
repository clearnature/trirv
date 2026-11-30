// test60_raii_dup —— 0.1.34 T5+：兄弟作用域同名 RAII 对象
// 函数级 dtor 粒度（已知边界）：两个 r 都活到函数尾，dtor 逆序。
int log_v = 0;
class R {
    int id;
public:
    R(int i) : id(i) { log_v = log_v + id * 10; }
    ~R() { log_v = log_v + id; }
};
int f() {
    { R r(1); }                    // ctor +10
    { R r(2); }                    // ctor +20
    return 0;                      // dtor 在 return 前展开（既有语义）
}
int main() {
    int x; x = f();                // dtor r2(+2), r1(+1) → log=33
    return x + log_v;              // 33
}
