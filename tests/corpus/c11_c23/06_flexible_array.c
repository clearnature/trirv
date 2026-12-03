struct F { int n; int a[]; };
int main(void) {
    if (sizeof(struct F) != 9) return 1;
    struct F f;
    f.n = 3;
    if (f.n != 3) return 2;
    return 0;
}
