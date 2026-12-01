/* tri_port_rt.c —— cpp 前端自举的 guest 运行库（0.1.16/0.1.18）。
 *
 * trirv_cc 编译 tricpp 时链接：trirv_libc(malloc) + trirv_musl(string)
 * + 本文件（stdio 全量 + cpp 实际用到而两个库缺失的符号）。
 *
 * stdio 为无缓冲实现：FILE 结构只有 fd/EOF/ERR；stdin/stdout/stderr
 * 用保留指针 0/1/2 表示（port/stdio.h 的宏），不落内存对象。
 * 格式化只覆盖 cpp 语料实际用到的面：%s %c %d %u %x %% + 宽度/0 填充
 * + l/z 长度修饰（一律按 9-tryte 字读取）。
 * 依赖 syscall 内建：openat/read/write/lseek/close。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

int openat(int dirfd, const char *path, int flags, int mode);
int read(int fd, void *buf, int n);
int write(int fd, const void *buf, int n);
int lseek(int fd, long off, int whence);
int close(int fd);
int read8(int fd, void *buf, int n_octets);
int write8(int fd, const void *buf, int n_octets);

struct __TRI_FILE {
    int fd;
    int eof;
    int err;
    int binary;      /* 0.1.20：octet 通道（"wb"/"rb" 的 b） */
};

static int fd_of(FILE *f) {
    if (f == (FILE *)0) return 0;
    if (f == (FILE *)1) return 1;
    if (f == (FILE *)2) return 2;
    return f->fd;
}

static int file_binary(FILE *f) {
    if (!f || f == (FILE *)0 || f == (FILE *)1 || f == (FILE *)2) return 0;
    return f->binary;
}

/* ---------------- stdio ---------------- */
FILE *fopen(const char *path, const char *mode) {
    int flags = 0;
    if (!path || !mode) return NULL;
    if (mode[0] == 'w') flags = 577;          /* O_WRONLY|O_CREAT|O_TRUNC */
    else if (mode[0] == 'a') flags = 1153;    /* O_WRONLY|O_CREAT|O_APPEND */
    else flags = 0;                           /* O_RDONLY */
    int fd = openat(0, path, flags, 420);     /* 0644 十进制 */
    if (fd < 0) return NULL;
    FILE *f = (FILE *)malloc(sizeof(struct __TRI_FILE));
    if (!f) { close(fd); return NULL; }
    f->fd = fd; f->eof = 0; f->err = 0;
    f->binary = strchr(mode, 'b') != NULL;
    return f;
}

FILE *fdopen(int fd, const char *mode) {
    FILE *f = (FILE *)malloc(sizeof(struct __TRI_FILE));
    if (!f) return NULL;
    f->fd = fd; f->eof = 0; f->err = 0;
    f->binary = mode && strchr(mode, 'b') != NULL;
    return f;
}

int fclose(FILE *f) {
    if (!f) return -1;
    if (f == (FILE *)0 || f == (FILE *)1 || f == (FILE *)2) return 0;
    int r = close(f->fd);
    free(f);
    return r;
}

int fflush(FILE *f) { (void)f; return 0; }

int fread(void *p, int size, int n, FILE *f) {
    if (!f || size <= 0 || n <= 0) return 0;
    if (f->eof || f->err) return 0;
    int total = size * n;
    char *q = (char *)p;
    int got = 0;
    while (got < total) {
#ifdef __TRIRV_BINCHAR__
        /* binary_c：char 是 2-tryte _BinChar，read8 逐 octet 解 [lo,hi] */
        int r = read8(fd_of(f), q + got, total - got);
#else
        int r = read(fd_of(f), q + got, total - got);
#endif
        if (r <= 0) { f->eof = 1; break; }
        got += r;
    }
    return got / size;
}

int fwrite(const void *p, int size, int n, FILE *f) {
    if (!f || size <= 0 || n <= 0) return 0;
    int total = size * n;
    const char *q = (const char *)p;
    int put = 0;
    if (file_binary(f)) {
#ifdef __TRIRV_BINCHAR__
        /* binary_c：char 本身即 [lo,hi] 双 tryte 视图，直接交 write8。 */
        while (put < total) {
            int chunk = total - put;
            if (chunk > 512) chunk = 512;
            int r = write8(fd_of(f), q + put, chunk);
            if (r <= 0) { f->err = 1; break; }
            put += r;
        }
        return put / size;
#else
        /* octet 通道：guest char 只能装 0..242，243..255 必须按
         * [lo=o%243, hi=o/243] 两 tryte 交给 write8 解码。 */
        char pairs[1024];
        while (put < total) {
            int chunk = total - put;
            if (chunk > 512) chunk = 512;
            for (int i = 0; i < chunk; i++) {
                unsigned c = (unsigned)(unsigned char)q[put + i];
                pairs[2 * i] = (char)(c % 243);
                pairs[2 * i + 1] = (char)((c / 243) % 3);
            }
            int r = write8(fd_of(f), pairs, chunk);
            if (r <= 0) { f->err = 1; break; }
            put += r;
        }
        return put / size;
#endif
    }
    while (put < total) {
#ifdef __TRIRV_BINCHAR__
        int r = write8(fd_of(f), q + put, total - put);
#else
        int r = write(fd_of(f), q + put, total - put);
#endif
        if (r <= 0) { f->err = 1; break; }
        put += r;
    }
    return put / size;
}

int fseek(FILE *f, int off, int whence) {
    if (!f) return -1;
    f->eof = 0;
    return lseek(fd_of(f), off, whence) < 0 ? -1 : 0;
}

int ftell(FILE *f) {
    if (!f) return -1;
    return lseek(fd_of(f), 0, 1);
}

int fgetc(FILE *f) {
    if (!f) return -1;
    if (f->eof || f->err) return -1;
    if (file_binary(f)) {
        /* 0.1.36 二进制读：octet 经 read8 编 [lo,hi] 两 tryte，解码回 0..255 */
        char pair[2];
        int n = read8(fd_of(f), pair, 1);
        if (n != 1) { f->eof = 1; return -1; }
        return (int)(pair[0] % 243) + 243 * (int)(pair[1] % 243);
    }
    char c;
    if (fread(&c, 1, 1, f) != 1) return -1;
    return (unsigned char)c;
}

/* 0.1.36：guest 二进制读扩展。标准 fread 的 1-tryte char 无法无损装下
 * octet 243..255；本函数把每 octet 以 [lo=o%243,hi=o/243] 两 tryte
 * 写入目标（与 VM read8 同格式），返回读取的 octet 数。调用方须分配
 * 2*n 字节缓冲。文本模式无意义（文本请用 fread/fgets）。 */
int fread8(FILE *f, void *p, int n_octets) {
    if (!f || n_octets <= 0) return 0;
    if (f->eof || f->err) return 0;
    int n = read8(fd_of(f), p, n_octets);
    if (n < 0) { f->err = 1; return 0; }
    if (n < n_octets) f->eof = 1;
    return n;
}

char *fgets(char *buf, int n, FILE *f) {
    int i = 0;
    if (!buf || n <= 0) return NULL;
    while (i < n - 1) {
        int c = fgetc(f);
        if (c < 0) { if (i == 0) return NULL; break; }
        buf[i++] = (char)c;
        if (c == '\n') break;
    }
    buf[i] = 0;
    return buf;
}

int fputc(int c, FILE *f) {
    if (file_binary(f)) {
        char pair[2];
        if (c < 0 || c > 255) return -1;
        pair[0] = (char)(c % 243);
        pair[1] = (char)((c / 243) % 3);
        if (write8(fd_of(f), pair, 1) != 1) { f->err = 1; return -1; }
        return c;
    }
    char ch = (char)c;
    return fwrite(&ch, 1, 1, f) == 1 ? c : -1;
}

int fputs(const char *s, FILE *f) {
    int n = strlen(s);
    fwrite(s, 1, n, f);
    return n;
}

int puts(const char *s) {
    fputs(s, (FILE *)1);
    fputc('\n', (FILE *)1);
    return 0;
}

int putchar(int c) { return fputc(c, (FILE *)1); }

/* ---------------- 格式化 ---------------- */
static int emit_ch(char *buf, int n, int *pos, char c) {
    int p = *pos;
    if (buf && p < n - 1) buf[p] = c;
    *pos = p + 1;
    return 0;
}

static int emit_pad(char *buf, int n, int *pos, char c, int k) {
    while (k-- > 0) emit_ch(buf, n, pos, c);
    return 0;
}

static int emit_uint(char *buf, int n, int *pos, unsigned v, int base,
                     int upper, int width, int zero) {
    char tmp[48];
    int k = 0;
    if (v == 0) tmp[k++] = '0';
    while (v > 0) {
        int d = (int)(v % (unsigned)base);
        v = v / (unsigned)base;
        tmp[k++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
    }
    if (width > k) emit_pad(buf, n, pos, zero ? '0' : ' ', width - k);
    while (k > 0) emit_ch(buf, n, pos, tmp[--k]);
    return 0;
}

static int emit_int(char *buf, int n, int *pos, int v, int width, int zero) {
    unsigned m;
    int neg = 0;
    if (v < 0) { neg = 1; m = (unsigned)(-v); } else m = (unsigned)v;
    int digits = 1;
    unsigned t = m;
    while (t >= 10) { t /= 10; digits++; }
    if (width > digits + neg) emit_pad(buf, n, pos, zero ? '0' : ' ', width - digits - neg);
    if (neg) emit_ch(buf, n, pos, '-');
    return emit_uint(buf, n, pos, m, 10, 0, 0, 0);
}

int vsnprintf(char *buf, int n, const char *fmt, va_list ap) {
    int pos = 0;
    if (!fmt) return 0;
    while (*fmt) {
        if (*fmt != '%') { emit_ch(buf, n, &pos, *fmt++); continue; }
        fmt++;
        int zero = 0, width = 0, prec = -1;
        if (*fmt == '-') fmt++;
        if (*fmt == '0') { zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        if (*fmt == '.') {
            fmt++;
            if (*fmt == '*') { fmt++; prec = va_arg(ap, int); }
            else { prec = 0; while (*fmt >= '0' && *fmt <= '9') { prec = prec * 10 + (*fmt - '0'); fmt++; } }
        }
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') fmt++;
        char spec = *fmt;
        if (spec) fmt++;
        if (spec == 's') {
            char *s = va_arg(ap, char *);
            if (!s) s = "(null)";
            int len = strlen(s);
            if (prec >= 0 && len > prec) len = prec;
            if (width > len) emit_pad(buf, n, &pos, ' ', width - len);
            for (int i = 0; i < len; i++) emit_ch(buf, n, &pos, s[i]);
        } else if (spec == 'c') {
            emit_ch(buf, n, &pos, (char)va_arg(ap, int));
        } else if (spec == 'd' || spec == 'i') {
            emit_int(buf, n, &pos, va_arg(ap, int), width, zero);
        } else if (spec == 'u') {
            emit_uint(buf, n, &pos, (unsigned)va_arg(ap, int), 10, 0, width, zero);
        } else if (spec == 'x' || spec == 'X') {
            emit_uint(buf, n, &pos, (unsigned)va_arg(ap, int), 16, spec == 'X', width, zero);
        } else if (spec == '%') {
            emit_ch(buf, n, &pos, '%');
        } else if (spec) {
            emit_ch(buf, n, &pos, '%');
            emit_ch(buf, n, &pos, spec);
        }
    }
    if (buf && n > 0) {
        if (pos < n) buf[pos] = 0;
        else buf[n - 1] = 0;
    }
    return pos;
}

int snprintf(char *buf, int n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    /* sprintf 无界：显式大上限。勿写 1<<28——本征方言 << 是 ×3^k，
       宿主/guest 语义不同（虽都足够大，但意图必须无歧义）。 */
    int r = vsnprintf(buf, 1000000000, fmt, ap);
    va_end(ap);
    return r;
}

int printf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, 1024, fmt, ap);
    va_end(ap);
    if (n > 1023) n = 1023;
#ifdef __TRIRV_BINCHAR__
    write8(1, buf, n);
#else
    write(1, buf, n);
#endif
    return n;
}

int vfprintf(FILE *f, const char *fmt, va_list ap) {
    char buf[1024];
    int n = vsnprintf(buf, 1024, fmt, ap);
    if (n > 1023) n = 1023;
#ifdef __TRIRV_BINCHAR__
    write8(fd_of(f), buf, n);
#else
    write(fd_of(f), buf, n);
#endif
    return n;
}

int fprintf(FILE *f, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, 1024, fmt, ap);
    va_end(ap);
    if (n > 1023) n = 1023;
#ifdef __TRIRV_BINCHAR__
    write8(fd_of(f), buf, n);
#else
    write(fd_of(f), buf, n);
#endif
    return n;
}

/* 极简 sscanf：%s（宽度）/ %d / %x（宽度）与字面量/空白匹配。
 * trirv_cc 自举源只用这几种（TRVO 行解析/寄存器解析）。 */
int sscanf(const char *s, const char *fmt, ...) {
    va_list ap;
    int cnt = 0;
    va_start(ap, fmt);
    while (*fmt) {
        if (*fmt == ' ' || *fmt == '\t') {
            while (*s == ' ' || *s == '\t') s++;
            fmt++;
            continue;
        }
        if (*fmt != '%') {
            if (*s != *fmt) break;
            s++; fmt++;
            continue;
        }
        fmt++;
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        char spec = *fmt;
        if (!spec) break;
        fmt++;
        if (spec == 's') {
            char *d = va_arg(ap, char *);
            int n = 0;
            while (*s && *s != ' ' && *s != '\t' && *s != '\n' &&
                   (width == 0 || n < width)) d[n++] = *s++;
            d[n] = 0;
            cnt++;
        } else if (spec == 'd') {
            int neg = 0, v = 0, n = 0;
            if (*s == '-') { neg = 1; s++; }
            while (*s >= '0' && *s <= '9' && (width == 0 || n < width)) {
                v = v * 10 + (*s - '0'); s++; n++;
            }
            int *p = va_arg(ap, int *);
            *p = neg ? -v : v;
            cnt++;
        } else if (spec == 'x' || spec == 'X') {
            unsigned v = 0;
            int n = 0;
            for (;;) {
                int d;
                char c = *s;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                else break;
                if (width && n >= width) break;
                v = v * 16 + (unsigned)d; s++; n++;
            }
            unsigned *p = va_arg(ap, unsigned *);
            *p = v;
            cnt++;
        } else if (spec == '%') {
            if (*s != '%') break;
            s++;
        } else break;
    }
    va_end(ap);
    return cnt;
}

char *strerror(int e) {
    switch (e) {
    case 0: return "Success";
    case 2: return "No such file or directory";
    case 4: return "Interrupted system call";
    case 5: return "Input/output error";
    case 9: return "Bad file descriptor";
    case 11: return "Resource temporarily unavailable";
    case 12: return "Out of memory";
    case 13: return "Permission denied";
    case 17: return "File exists";
    case 22: return "Invalid argument";
    case 28: return "No space left on device";
    default: return "Unknown error";
    }
}

void perror(const char *s) {
    if (s && *s) { fprintf(stderr, "%s: ", s); }
    fprintf(stderr, "syscall error\n");
}

/* ---------------- cpp 用到的缺失符号 ---------------- */
int strlen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

#ifndef __TRIRV_MEM_BYTES__
void *memmove(void *d, const void *s, int n) {
    char *dd = (char *)d;
    const char *ss = (const char *)s;
    if (dd < ss) { for (int i = 0; i < n; i++) dd[i] = ss[i]; }
    else if (dd > ss) { for (int i = n - 1; i >= 0; i--) dd[i] = ss[i]; }
    return d;
}
#endif

char *strdup(const char *s) {
    if (!s) return NULL;
    int n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (!p) return NULL;
    memcpy(p, s, n);
    return p;
}

char *strncpy(char *d, const char *s, int n) {
    int i = 0;
    while (i < n && s[i]) { d[i] = s[i]; i++; }
    while (i < n) d[i++] = 0;
    return d;
}

char *strncat(char *d, const char *s, int n) {
    char *p = d + strlen(d);
    while (n-- > 0 && *s) *p++ = *s++;
    *p = 0;
    return d;
}

char *strstr(const char *s, const char *sub) {
    if (!*sub) return (char *)s;
    for (; *s; s++) {
        const char *a = s, *b = sub;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return (char *)s;
    }
    return NULL;
}

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) break;
    }
    return (char *)last;
}

char *strtok_r(char *s, const char *delim, char **save) {
    char *p = s ? s : *save;
    if (!p) return NULL;
    while (*p && strchr(delim, *p)) p++;
    if (!*p) { *save = p; return NULL; }
    char *start = p;
    while (*p && !strchr(delim, *p)) p++;
    if (*p) { *p = 0; p++; }
    *save = p;
    return start;
}

static char *STOK_SAVE;
char *strtok(char *s, const char *delim) {
    return strtok_r(s, delim, &STOK_SAVE);
}

int isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

long atol(const char *s) {
    long sign = 1, v = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return sign * v;
}

void abort(void) { exit(134); }

/* 自举环境无环境变量：返回 NULL（trirv_cc 的调试开关全部退化为关闭，
 * TRV_FORMAT 未设 → 默认 TRV2）。 */
char *getenv(const char *name) { (void)name; return NULL; }


/* 自举期无 host cwd 查询：返回 "."（文件打开用调用方给的相对路径）。 */
char *getcwd(char *buf, int size) {
    if (buf && size > 0) {
        buf[0] = '.';
        if (size > 1) buf[1] = 0;
    }
    return buf;
}


/* 自举期路径规范化：直接复制（VM 打开路径按调用方给的相对/绝对串）。 */
char *realpath(const char *path, char *resolved) {
    int n;
    char *d = resolved;
    if (!d) d = (char *)malloc((strlen(path) + 1) * (int)sizeof(char));
    if (!d) return NULL;
    n = strlen(path);
    memcpy(d, path, (n + 1) * (int)sizeof(char));
    return d;
}
