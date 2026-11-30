// test64_use_before_decl —— 0.1.37 负例：全局变量先用后声明
class D {
public:
    D() {}
    ~D() { g = 1; }        // L5：g 尚未声明
};
int g = 0;                 // L7
int main() { D d; return g; }
