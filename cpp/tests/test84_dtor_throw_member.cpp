int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct E { int i; E() { acc(1); } ~E() { acc(2); throw 5; } };
struct F { int i; F() { acc(3); } ~F() { acc(4); } };
struct H {
    E e;
    F f;
    int k;
    H() { acc(6); }
};
int main() {
    int r = 0;
    try { H h; acc(500); } catch (int e) { r = e; }
    return g % 251;
}
