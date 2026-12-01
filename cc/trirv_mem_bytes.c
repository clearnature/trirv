/* trirv_mem_bytes.c —— 1-tryte 字节单位的 mem*（guest binary_c 专用）。
 *
 * `__tryte` 是原生 5-trit 存储单元（size=1，0..242），不走 binary-char
 * 的 `_BinChar`（size=2）映射。TCC 的 byte count（sizeof/data_offset）
 * 以 tryte 为字节单位，因此循环 n 次 = 搬 n 个 tryte。
 * 字符串函数仍由 bchar 库提供（按字符元素计数）；本文件只定义 mem*，
 * 不要与 bchar 库的 mem* 同时链接（用 -D__TRIRV_MEM_BYTES__ 排除）。 */
void *memcpy(void *d, const void *s, int n)
{
    __tryte *dd = d;
    const __tryte *ss = s;
    int i;
    for (i = 0; i < n; i++)
        dd[i] = ss[i];
    return d;
}

void *memmove(void *d, const void *s, int n)
{
    __tryte *dd = d;
    const __tryte *ss = s;
    int i;
    if (dd < ss) {
        for (i = 0; i < n; i++)
            dd[i] = ss[i];
    } else {
        for (i = n - 1; i >= 0; i--)
            dd[i] = ss[i];
    }
    return d;
}

void *memset(void *d, int c, int n)
{
    __tryte *dd = d;
    int i;
    for (i = 0; i < n; i++)
        dd[i] = (__tryte)c;
    return d;
}

int memcmp(const void *a, const void *b, int n)
{
    const __tryte *aa = a, *bb = b;
    int i;
    for (i = 0; i < n; i++) {
        if (aa[i] != bb[i])
            return aa[i] < bb[i] ? -1 : 1;
    }
    return 0;
}
