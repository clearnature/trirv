// test68b_ternary_types —— 第一档反例：三目限算术型 / 同型指针
class C {
public:
    int v;
    C() : v(0) {}
};
int main() {
    int a = 1;
    char ch = 'a';
    int* ip = &a;
    char* cp = &ch;
    C c;
    int* r = a ? ip : cp;          // E0：指针 pointee 不同型
    int* s = a ? ip : c;           // E0：指针 / 类对象
    int t = a ? 1 : c;             // E0：算术型 / 类对象
    return a;
}
