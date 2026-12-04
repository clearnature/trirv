int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct M { int i; M() { acc(1); } ~M() { acc(2); } };
struct T : public M {
    int k;
    T() { acc(3); }
    ~T() { acc(4); throw 9; }
};
int main() {
    int r = 0;
    try { T t; acc(500); } catch (int e) { r = e; }
    return g % 251;
}
