int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct M {
    int id;
    M(int v) : id(v) { acc(v); if (v == 2) throw 5; }
    ~M() { acc(id * 10); }
};
struct N { int q; N() { acc(100); } ~N() { acc(200); } };
struct D : public N {
    M m1;
    M m2;
    int s;
    D(int a, int b) : m2(b), m1(a), s(0) { acc(300); }
    ~D() { acc(999); }
};
int main() {
    int r = 0;
    try { D d(1, 2); acc(501); } catch (int e) { r = r * 10 + e; }
    acc(1000);
    try { D e2(1, 0); acc(502); } catch (int e) { acc(e + 6000); }
    acc(g % 251);
    return g % 251;
}
