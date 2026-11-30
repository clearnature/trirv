// test53_mi_virtual —— 0.1.33 T5：多继承虚分派（位 0/位 1 两表）
class VA {
public:
    VA() {}
    virtual int fa() { return 1; }
};
class VB {
public:
    VB() {}
    virtual int fb() { return 2; }
};
class D : public VA, public VB {
public:
    D() {}
    int fa() { return 10; }
    int fb() { return 20; }
};
int main() {
    D obj;
    VA* pa = &obj;
    VB* pb = &obj;
    int r = pa->fa() + pb->fb();  // 10 + 20 = 30
    VA va;
    VB vb;
    int s = va.fa() + vb.fb();    // 1 + 2 = 3
    return r + s;                 // 33
}
