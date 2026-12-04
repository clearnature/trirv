// test66d_compound_const_method —— 第一档反例：const 方法内不得对成员复合赋值 / 自增
class C {
    int n;
public:
    C() : n(0) {}
    int bump() const { n++; return n; }       // K1：const 方法内写成员
};
int main() {
    C c;
    return c.bump();
}
