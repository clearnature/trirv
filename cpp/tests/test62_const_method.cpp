// test62_const_method —— 0.1.37 负例：const 对象/引用不得调非 const 方法
class C {
    int v;
public:
    C(int x) : v(x) {}
    int get() { return v; }        // 非 const
};
int f(const C& c) { return c.get(); }
int main() { C c(1); return f(c); }
