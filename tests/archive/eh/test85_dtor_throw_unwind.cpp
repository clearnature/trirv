int g = 0;
int acc(int v) { g = (g * 3 + v) % 99991; return v; }
struct A { int i; ~A() { acc(1); throw 2; } };
int main() {
    try {
        A a;
        throw 7;
    } catch (int e) {
        acc(100);
    }
    return g % 251;
}
