int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct A { int i; ~A() { acc(11); } };
struct B { int i; ~B() { acc(12); } };
int boom() { A a; B b; acc(100); throw 3; }
struct C { int i; C() { acc(50); } ~C() { acc(99); } };
int main() {
    int r = 0;
    try { r = boom(); } catch (int e) { r = e; }
    {
        C c;
        acc(200);
    }
    try {
        C *p = new C;
        acc(300);
        throw 1;
        delete p;
    } catch (int e) {
        r = r * 10 + e;
    }
    return g % 251;
}
