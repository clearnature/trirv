#include <sys/time.h>
/* tri-tcc 第二列 syscall 适配层（仅供 trirv-tcc 构建 tricpp 使用）。
 * trirv_cc 把 openat/read/write/... 当 syscall 内建；tri-tcc 用
 * __tri_syscall(n,a0..a5)（tri-link 前置代码块），这里按同一组 syscall 号
 * 提供同名包装，使 cpp/c/port/tri_port_rt.c 与 trirv_libc.c 原样复用。 */
__tint __tri_syscall(long n, long a0, long a1, long a2, long a3, long a4, long a5);
/* 6000+ 号 syscall 由 VM 把负返回值转成 2^64+v（二进制 ABI 二补码），
 * 再取 int 不会按 3^45 取模截成 81 之类。 */
#define TRI_SYS_RET(e) ((int)(e))
int openat(int dirfd, const char *path, int flags, int mode) {
    return TRI_SYS_RET(__tri_syscall(6056, dirfd, (long)path, flags, mode, 0, 0));
}
int open(const char *p, int flags, int mode) {
    return TRI_SYS_RET(__tri_syscall(6056, 0, (long)p, flags, mode, 0, 0));
}
int close(int fd) { return TRI_SYS_RET(__tri_syscall(6057, fd, 0, 0, 0, 0, 0)); }
int lseek(int fd, int off, int whence) {
    return TRI_SYS_RET(__tri_syscall(6062, fd, off, whence, 0, 0, 0));
}
int read(int fd, void *buf, int n) {
    return TRI_SYS_RET(__tri_syscall(6063, fd, (long)buf, n, 0, 0, 0));
}
int write(int fd, const void *buf, int n) {
    return TRI_SYS_RET(__tri_syscall(6064, fd, (long)buf, n, 0, 0, 0));
}
int read8(int fd, void *buf, int n) {
    return TRI_SYS_RET(__tri_syscall(11000, fd, (long)buf, n, 0, 0, 0));
}
int write8(int fd, const void *buf, int n) {
    return TRI_SYS_RET(__tri_syscall(11001, fd, (long)buf, n, 0, 0, 0));
}
int brk(int addr) { return TRI_SYS_RET(__tri_syscall(6214, addr, 0, 0, 0, 0, 0)); }
int unlink(const char *p) { return TRI_SYS_RET(__tri_syscall(6087, (long)p, 0, 0, 0, 0, 0)); }
int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (tv) { tv->tv_sec = 0; tv->tv_usec = 0; }
    return 0;
}
int remove(const char *p) { return unlink(p); }
int rename(const char *a, const char *b) {
    return TRI_SYS_RET(__tri_syscall(6082, (long)a, (long)b, 0, 0, 0, 0));
}
void exit(int code) { __tri_syscall(93, code, 0, 0, 0, 0, 0); }
