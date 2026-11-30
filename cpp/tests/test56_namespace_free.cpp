// test56_namespace_free —— 0.1.33 T5：命名空间内自由函数 + 方法与重载
namespace geo {
    int nsval(int z) { return z; }
    class Box {
        int v;
    public:
        Box(int x) : v(x) {}
        int get() { return v + nsval(5); }
    };
    int add(int a, int b) { return a + b + 5; }
    int add(int a) { return a + 5; }
}
int main() {
    geo::Box b(3);
    int r; r = b.get();            // 3+5 = 8
    int s; s = geo::add(2, 4);     // 2+4+5 = 11
    int t; t = geo::add(2);        // 2+5 = 7
    return r + s + t;              // 26
}
