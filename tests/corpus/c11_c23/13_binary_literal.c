int main(void) {
    int x = 0b1010;
    int y = 0B1111'0000;
    if (x != 10) return 1;
    if (y != 240) return 2;
    return 0;
}
