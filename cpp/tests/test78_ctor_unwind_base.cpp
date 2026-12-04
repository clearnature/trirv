int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct A { int i; A() { acc(1); } ~A() { acc(11); } };
struct B { int i; B(int x) { acc(2); if (x) throw 7; } ~B() { acc(12); } };
struct C : public A, public B {
    int m;
    C(int x) : B(x) { acc(3); }
    ~C() { acc(99); }
};
int main() {
    int r = 0;
    try {
        C c(1);
        acc(500);
    } catch (int e) {
        r = e;
    }
    acc(1000);
    try {
        C d(0);
        acc(300);
    } catch (int e) {
        acc(e + 4000);
    }
    acc(g % 251);
    return g % 251;
}
