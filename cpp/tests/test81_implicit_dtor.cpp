int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct M { int i; M() { acc(1); } ~M() { acc(2); } };
struct W1 { M m; int n; };
struct W2 : public M { int q; };
struct W3 : public W1 { M m2; };
int main() {
    int r = 0;
    {
        W1 a;
        W2 b;
        W3 c;
        r = a.n * 0 + b.q * 0 + c.m2.i * 0 + 7;
    }
    acc(1000);
    {
        W1 arr;
        try { throw 3; } catch (int e) { r = r * 10 + e; }
    }
    return g % 251;
}
