struct P { int x, y; };
int main(void) {
    struct P p = { .y = 2, .x = 1 };
    int a[4] = { [2] = 7, [0] = 5 };
    if (p.x != 1 || p.y != 2) return 1;
    if (a[0] != 5 || a[2] != 7 || a[1] != 0) return 2;
    return 0;
}
