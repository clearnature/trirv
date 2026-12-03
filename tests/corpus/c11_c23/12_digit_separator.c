int main(void) {
    int x = 1'000'000;
    unsigned y = 0x12'34u;
    if (x != 1000000) return 1;
    if (y != 0x1234) return 2;
    return 0;
}
