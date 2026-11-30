// test57_fwd_method —— 0.1.33 T5：前向声明 + 不完整类型指针成员 + 后续完整定义
class Outer;
class Holder {
public:
    Outer* p;
    Holder(Outer* q) : p(q) {}
};
class Outer {
    int v;
public:
    Outer(int x) : v(x) {}
    int get() { return v; }
};
int peek(Holder h) { return h.p->get(); }
int main() {
    Outer o(5);
    Holder h(&o);
    return peek(h);                // 5
}
