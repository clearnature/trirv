int main(void) {
    if (_Alignof(char) != 1) return 1;
    if (_Alignof(int) != 9) return 2;
    if (_Alignof(long long) != 9) return 3;
    return 0;
}
