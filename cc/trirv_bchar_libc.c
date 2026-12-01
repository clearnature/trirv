/* trirv_bchar_libc.c —— B3.0 binary-char 字符串/内存子集。
 *
 * 以 `TRV_BINARY_CHAR=1` 编译：char = _BinChar（2 tryte，0..255）。
 * 供 binary_c profile 的 TCC 源码使用；malloc 由 trirv_libc 提供。
 */
#define __TRIRV_NO_BINARY_INT__ 1

int malloc(int);
void free(void *);

int strlen(const char *s)
{
    int n = 0;
    while (s[n] != 0)
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && a[i] == b[i])
        i++;
    if (a[i] == b[i])
        return 0;
    return a[i] < b[i] ? -1 : 1;
}

int strncmp(const char *a, const char *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
        if (!a[i])
            return 0;
    }
    return 0;
}

char *strcpy(char *d, const char *s)
{
    int i = 0;
    while ((d[i] = s[i]) != 0)
        i++;
    return d;
}

char *strncpy(char *d, const char *s, int n)
{
    int i;
    for (i = 0; i < n && s[i]; i++)
        d[i] = s[i];
    for (; i < n; i++)
        d[i] = 0;
    return d;
}

char *strchr(const char *s, int c)
{
    int i;
    for (i = 0; s[i]; i++)
        if (s[i] == c)
            return (char *)(s + i);
    return c == 0 ? (char *)(s + i) : 0;
}

char *strrchr(const char *s, int c)
{
    int i, last = -1;
    for (i = 0; s[i]; i++)
        if (s[i] == c)
            last = i;
    if (c == 0)
        return (char *)(s + i);
    return last < 0 ? 0 : (char *)(s + last);
}

char *strstr(const char *h, const char *n)
{
    int i, j;
    if (!n[0])
        return (char *)h;
    for (i = 0; h[i]; i++) {
        for (j = 0; n[j] && h[i + j] == n[j]; j++)
            ;
        if (!n[j])
            return (char *)(h + i);
    }
    return 0;
}

void *memcpy(void *d, const void *s, int n)
{
    char *dd = d;
    const char *ss = s;
    int i;
    for (i = 0; i < n; i++)
        dd[i] = ss[i];
    return d;
}

void *memmove(void *d, const void *s, int n)
{
    char *dd = d;
    const char *ss = s;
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
    char *dd = d;
    int i;
    for (i = 0; i < n; i++)
        dd[i] = (char)c;
    return d;
}

int memcmp(const void *a, const void *b, int n)
{
    const char *aa = a, *bb = b;
    int i;
    for (i = 0; i < n; i++) {
        if (aa[i] != bb[i])
            return aa[i] < bb[i] ? -1 : 1;
    }
    return 0;
}

char *strdup(const char *s)
{
    int n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (!d)
        return 0;
    memcpy(d, s, n);
    return d;
}
