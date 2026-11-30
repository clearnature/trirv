// test63_unrelated_static_cast —— 0.1.37 负例：static_cast 无关类指针
class A { public: A() {} };
class B { public: B() {} };
int main() {
    A a;
    B* p = static_cast<B*>(&a);
    return p != 0;
}
