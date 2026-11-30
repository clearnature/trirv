// test65_incomplete_member —— 0.1.37 负例：不完整类型成员调用
class B;
class A {
public:
    B* p;
    A() : p(0) {}
    int val() { return p->get(); }   // L7：B 尚未完整定义
};
class B {
    int v;
public:
    B() : v(7) {}
    int get() { return v; }
};
int main() { A a; B b; a.p = &b; return a.val(); }
