#ifndef PORT_TCC_SETJMP_H
#define PORT_TCC_SETJMP_H
typedef struct { long data[8]; } jmp_buf[1];
int setjmp(jmp_buf);
void longjmp(jmp_buf, int);
#endif
