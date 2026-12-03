#define KIND(x) _Generic((x), int: 1, long: 2, default: 3)
int main(void) {
    int x = 0;
    int k = _Generic(x++, int: 1, default: 2);
    if (k != 1) return 1;
    if (x != 0) return 2;             /* controlling expr not evaluated */
    if (KIND(1) != 1) return 3;
    if (KIND(1L) != 2) return 4;
    if (KIND((char)1) != 3) return 5;
    return 0;
}
