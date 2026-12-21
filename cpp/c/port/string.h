#ifndef PORT_STRING_H
#define PORT_STRING_H
char *strdup(const char *s);
int strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, int n);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, int n);
char *strcat(char *d, const char *s);
char *strncpy(char *d, const char *s, int n);
char *strncat(char *d, const char *s, int n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *s, const char *sub);
char *strtok_r(char *s, const char *delim, char **save);
char *strtok(char *s, const char *delim);
void *memcpy(void *d, const void *s, int n);
void *memset(void *d, int c, int n);
void *memmove(void *d, const void *s, int n);
int memcmp(const void *a, const void *b, int n);
#endif
char *strpbrk(const char *s, const char *accept);
char *strerror(int e);
