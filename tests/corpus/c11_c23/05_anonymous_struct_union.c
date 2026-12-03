struct S {
    int a;
    union { int b; int c; };
    struct { int d; };
};
int main(void) {
    struct S s;
    s.a = 1; s.b = 2; s.d = 3;
    return (s.a + s.b + s.d == 6) ? 0 : 1;
}
