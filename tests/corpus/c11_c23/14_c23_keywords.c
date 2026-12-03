int main(void) {
    bool b = true;
    auto x = 1.5;
    constexpr int c = 3;
    static_assert(1);
    if (!b) return 1;
    if (sizeof(x) != 9) return 2;
    if (c != 3) return 3;
    return 0;
}
