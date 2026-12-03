int main(void) {
    const int ci = 3;
    typeof_unqual(ci) u = 4;
    u = 5;
    return (u == 5) ? 0 : 1;
}
