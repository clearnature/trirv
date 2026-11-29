#ifndef PORT_STDLIB_H
#define PORT_STDLIB_H
void *malloc(int n);
void *calloc(int n, int sz);
void *realloc(void *p, int n);
void free(void *p);
void exit(int code);
void abort(void);
int atoi(const char *s);
#endif
