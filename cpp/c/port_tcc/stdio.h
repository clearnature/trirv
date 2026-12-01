#ifndef PORT_TCC_STDIO_H
#define PORT_TCC_STDIO_H
#include <stdarg.h>
#include "port/stdio.h"
int sprintf(char *buf, const char *fmt, ...);
int fflush(FILE *f);
#endif
