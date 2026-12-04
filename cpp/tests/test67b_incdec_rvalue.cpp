// test67b_incdec_rvalue —— 第一档反例：++/-- 须左值、算术型或指针
class K {
public:
    int v;
};
int five() { return 5; }
int main() {
    int a = 1;
    int b = (a + 1)++;      // E0：非左值
    int c = 5++;            // E0：非左值
    int d = ++five();       // E0：非左值
    K k;
    k.v = 0;
    ++k;                    // E0：类类型 ++ = 子集外
    return a;
}
