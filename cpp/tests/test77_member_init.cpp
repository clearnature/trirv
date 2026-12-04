int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct M {
    int id;
    M(int v) : id(v) { acc(id * 10 + 1); }
    ~M() { acc(id * 10 + 2); }
};
struct H {
    M b;
    M a;
    int s;
    H(int x) : a(x + 1), b(x), s(acc(x + 5)) { acc(900); }
};
int main() {
    {
        H h(3);
        acc(h.a.id + h.b.id + h.s);
    }
    return g % 251;
}
