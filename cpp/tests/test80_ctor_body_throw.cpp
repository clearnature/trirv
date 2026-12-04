int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct A { int i; A() { acc(1); } ~A() { acc(11); } };
struct M { int i; M() { acc(2); } ~M() { acc(12); } };
struct T : public A {
    M m;
    int k;
    T(int x) : k(x) { acc(3); if (x) throw 4; acc(4); }
    ~T() { acc(99); }
};
int main() {
    int r = 0;
    try { T t(1); acc(501); } catch (int e) { r = e; }
    acc(1000);
    try { T u(0); acc(502); } catch (int e) { acc(e + 6000); }
    return g % 251;
}
