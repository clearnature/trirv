#ifndef PORT_STDIO_H
#define PORT_STDIO_H
typedef struct __TRI_FILE FILE;
#define stdin  ((FILE*)0)
#define stdout ((FILE*)1)
#define stderr ((FILE*)2)
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
FILE *fopen(const char *path, const char *mode);
FILE *fdopen(int fd, const char *mode);
int fclose(FILE *f);
int fread(void *p, int size, int n, FILE *f);
int fwrite(const void *p, int size, int n, FILE *f);
int fseek(FILE *f, int off, int whence);
int ftell(FILE *f);
int printf(const char *fmt, ...);
int fprintf(FILE *f, const char *fmt, ...);
int fgetc(FILE *f);
int fread8(FILE *f, void *p, int n_octets);
char *fgets(char *buf, int n, FILE *f);
int fputc(int c, FILE *f);
int fputs(const char *s, FILE *f);
int puts(const char *s);
int snprintf(char *buf, int n, const char *fmt, ...);
int sprintf(char *buf, const char *fmt, ...);
int vsnprintf(char *buf, int n, const char *fmt, va_list ap);
int vfprintf(FILE *f, const char *fmt, va_list ap);
int remove(const char *path);
void perror(const char *s);
#endif
