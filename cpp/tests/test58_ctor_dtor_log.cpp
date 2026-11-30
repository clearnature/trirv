// test58_ctor_dtor_log —— 0.1.33 T5：ctor/dtor 顺序可观测（函数级粒度）
int log_v = 0;
class R {
    int id;
public:
    R(int i) : id(i) { log_v = log_v + id * 10; }
    ~R() { log_v = log_v + id; }
};
int f() {
    R a(1);                        // +10
    R b(2);                        // +20
    return log_v;                  // 30
}
int main() {
    int x; x = f();                // 返回 30；f 退出 dtor b(2),a(1) → log=33
    return x + log_v;              // 30 + 33 = 63
}
