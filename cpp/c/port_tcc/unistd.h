#ifndef PORT_TCC_UNISTD_H
#define PORT_TCC_UNISTD_H
typedef long ssize_t;
typedef long off_t;
int read(int fd, void *buf, int count);
int write(int fd, const void *buf, int count);
int lseek(int fd, long offset, int whence);
int close(int fd);
int brk(int addr);
int unlink(const char *path);
int access(const char *path, int mode);
char *getcwd(char *buf, int size);
#endif
