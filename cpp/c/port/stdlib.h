#ifndef PORT_STDLIB_H
#define PORT_STDLIB_H
void *malloc(int n);
void *calloc(int n, int sz);
void *realloc(void *p, int n);
void free(void *p);
void exit(int code);
void abort(void);
int atoi(const char *s);
long atol(const char *s);
char *getenv(const char *name);
int sscanf(const char *s, const char *fmt, ...);
long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
long long strtoll(const char *s, char **end, int base);
unsigned long long strtoull(const char *s, char **end, int base);
char *realpath(const char *path, char *resolved);
#endif
