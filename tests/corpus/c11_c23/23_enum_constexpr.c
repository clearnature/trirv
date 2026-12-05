/* 枚举值可为整型常量表达式（C99 起）；数组维度可用枚举常量 */
enum { A = 1 + 2, B = A * 2, C = (B - A) / 2, NEG = -B };
int tab[B];
int main(void) {
    if (A != 3 || B != 6 || C != 1 || NEG != -6) return 1;
    if (sizeof(tab) / sizeof(tab[0]) != 6) return 2;
    { enum { D = A + B }; if (D != 9) return 3; }
    return 0;
}
