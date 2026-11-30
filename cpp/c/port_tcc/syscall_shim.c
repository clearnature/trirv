/* tri-tcc 第二列 syscall 适配层（仅供 trirv-tcc 构建 tricpp 使用）。
 * trirv_cc 把 openat/read/write/... 当 syscall 内建；tri-tcc 用
 * __tri_syscall(n,a0..a5)（tri-link 前置代码块），这里按同一组 syscall 号
 * 提供同名包装，使 cpp/c/port/tri_port_rt.c 与 trirv_libc.c 原样复用。 */
long __tri_syscall(long n, long a0, long a1, long a2, long a3, long a4, long a5);
int openat(int dirfd, const char *path, int flags, int mode) {
    return (int)__tri_syscall(56, dirfd, (long)path, flags, mode, 0, 0);
}
int close(int fd) { return (int)__tri_syscall(57, fd, 0, 0, 0, 0, 0); }
int lseek(int fd, int off, int whence) {
    return (int)__tri_syscall(62, fd, off, whence, 0, 0, 0);
}
int read(int fd, void *buf, int n) {
    return (int)__tri_syscall(63, fd, (long)buf, n, 0, 0, 0);
}
int write(int fd, const void *buf, int n) {
    return (int)__tri_syscall(64, fd, (long)buf, n, 0, 0, 0);
}
int read8(int fd, void *buf, int n) {
    return (int)__tri_syscall(5000, fd, (long)buf, n, 0, 0, 0);
}
int write8(int fd, const void *buf, int n) {
    return (int)__tri_syscall(5001, fd, (long)buf, n, 0, 0, 0);
}
int brk(int addr) { return (int)__tri_syscall(214, addr, 0, 0, 0, 0, 0); }
void exit(int code) { __tri_syscall(93, code, 0, 0, 0, 0, 0); }
