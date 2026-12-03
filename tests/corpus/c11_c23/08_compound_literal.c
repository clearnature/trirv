struct P { int x, y; };
static int sum(struct P p) { return p.x + p.y; }
int main(void) {
    struct P p = (struct P){ 3, 4 };
    if (sum((struct P){ 5, 6 }) != 11) return 1;
    if (p.x != 3 || p.y != 4) return 2;
    return 0;
}
