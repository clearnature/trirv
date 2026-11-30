// test51_operator_more —— 0.1.33 T5：成员运算符 + - == < >（数值/布尔返回子集）
class Vec {
    int x;
public:
    Vec(int a) : x(a) {}
    int operator+(const Vec& r) { return x + r.x; }
    int operator-(const Vec& r) { return x - r.x; }
    bool operator==(const Vec& r) { return x == r.x; }
    bool operator<(const Vec& r) { return x < r.x; }
    bool operator>(const Vec& r) { return x > r.x; }
    int get() { return x; }
};
int main() {
    Vec a(3);
    Vec b(4);
    int r; r = a + b;             // 7
    int s; s = b - a;             // 1
    int t; t = (a < b);           // 1
    int u; u = (a == b);          // 0
    int v; v = (b > a);           // 1
    return r * 10 + s * 20 + t * 3 + u + v; // 70+20+3+0+1 = 94
}
