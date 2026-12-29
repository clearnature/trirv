int main(void) {
    typeof(1 + 2L) x = 5;
    typeof(int) y = 7;
    if (sizeof(x) != 8) return 1;
    if (x + y != 12) return 2;
    return 0;
}
