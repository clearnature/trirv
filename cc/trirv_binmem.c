#define __TRIRV_NO_BINARY_INT__ 1
/* trirv_binmem.c —— B2.1 二进制字节缓冲原语（_BinChar 元素）。
 *
 * `_BinChar` 是 2-tryte 的 0..255 容器；本文件提供 ELF/TCC 需要的
 * 小端读写、字节拷贝/比较。数组元素按 _BinChar 计，不涉及宿主
 * 8-bit 打包；packing 到文件由 B3 的 fwrite 转换负责。
 */
typedef _BinChar bchar;

unsigned long __bm_rd8(const bchar *p, int i)
{
    return (unsigned long)p[i];
}

void __bm_wr8(bchar *p, int i, unsigned long v)
{
    p[i] = (_BinChar)v;
}

unsigned long __bm_rd16le(const bchar *p)
{
    return (unsigned long)p[0] + (unsigned long)p[1] * 256;
}

void __bm_wr16le(bchar *p, unsigned long v)
{
    p[0] = (_BinChar)(v % 256);
    p[1] = (_BinChar)((v / 256) % 256);
}

unsigned long __bm_rd32le(const bchar *p)
{
    unsigned long v = 0, k = 1;
    int i;
    for (i = 0; i < 4; i++) {
        v += (unsigned long)p[i] * k;
        k *= 256;
    }
    return v;
}

void __bm_wr32le(bchar *p, unsigned long v)
{
    int i;
    for (i = 0; i < 4; i++) {
        p[i] = (_BinChar)(v % 256);
        v /= 256;
    }
}

unsigned long __bm_rd64le(const bchar *p)
{
    unsigned long v = 0, k = 1;
    int i;
    for (i = 0; i < 8; i++) {
        v += (unsigned long)p[i] * k;
        k *= 256;
    }
    return v;
}

void __bm_wr64le(bchar *p, unsigned long v)
{
    int i;
    for (i = 0; i < 8; i++) {
        p[i] = (_BinChar)(v % 256);
        v /= 256;
    }
}

void __bm_memcpy(bchar *d, const bchar *s, int n)
{
    int i;
    for (i = 0; i < n; i++)
        d[i] = s[i];
}

int __bm_memcmp(const bchar *a, const bchar *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

int __bm_strlen(const bchar *s)
{
    int n = 0;
    while (s[n] != 0)
        n++;
    return n;
}
