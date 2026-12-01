#ifndef PORT_TCC_GLOB_H
#define PORT_TCC_GLOB_H
typedef struct { int gl_pathc; char **gl_pathv; } glob_t;
int glob(const char *pattern, int flags, int *errfunc, glob_t *pglob);
void globfree(glob_t *pglob);
#endif
