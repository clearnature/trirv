/* Guest TF45 常量编码回归：常量 > 2^64 的 raw 不能被截断。
 *
 * 旧 guest tri_tf45_raw 用 union/2^64 取低 64 位，100.5/1e8/1e300 等
 * 大 raw 常量全部变成 0；宿主路径正确，只有 guest 自举编译器错。
 * 本文件不依赖 libc，main 返回 0 = 全部通过，非 0 = 第一个失败项编号。
 */
int main(void)
{
    double a = 100.0;
    double b = 100.5;
    double c = 1e8;
    double d = 1e300;
    double e = -1e-300;
    double f = 2.5;
    double g = 0.5;
    double h = 0.25;
    double i = 1e-300;
    double j = 1e-9;
    double k = 1e100;

    if (a != 100.0) return 1;
    if ((int)b != 100) return 2;
    if ((int)(c / 1e6) != 100) return 3;
    if (!(d > 0.0)) return 4;
    if (!(e < 0.0)) return 5;
    if ((int)(f * 2.0) != 5) return 6;
    if ((int)((g + h) * 4.0) != 3) return 7;
    if ((int)(b * 2.0) != 201) return 8;
    if (!(i > 0.0)) return 9;
    if ((int)(j * 1e9 + 0.5) != 1) return 10;
    if (!(k > 0.0)) return 11;
    return 0;
}
