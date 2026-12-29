int main(void) {
    if (_Alignof(char) != 1) return 1;
    if (_Alignof(int) != 8) return 2;
    if (_Alignof(long long) != 8) return 3;
    return 0;
}
