struct S { _BitInt(5) v; };
int main(void) {
    _BitInt(5) a = 9;
    _BitInt(4) b = 9;
    unsigned _BitInt(4) c = 17;
    struct S s;
    s.v = 7;
    if ((int)a != 9) return 1;
    if ((int)b != -7) return 2;
    if ((int)c != 1) return 3;
    if ((int)s.v != 7) return 4;
    if (sizeof(_BitInt(5)) != 9) return 5;
    return 0;
}
