// test66c_compound_badtype —— 第一档反例：复合赋值限算术型 / 指针 ± 整型
class P {
public:
    int x;
    int y;
};
int main() {
    int a = 1;
    int b = 2;
    int* p = &a;
    int* q = &b;
    p /= 2;              // E0：指针不做 /= 
    q += q;              // E0：指针 += 指针
    P s;
    s.x = 1; s.y = 2;
    P t;
    t.x = 3; t.y = 4;
    s *= t;              // E0：对象复合赋值=子集外
    return a;
}
