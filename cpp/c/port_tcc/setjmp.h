#ifndef PORT_TCC_SETJMP_H
#define PORT_TCC_SETJMP_H
/* TriRV setjmp：setjmp 必须是调用点宏，不能是普通包装函数。
 * 普通函数会把 RA 指向包装函数；VM 保存/恢复后回不到 C 调用者。
 * 宏在调用者现场直接触发 syscall 5100，保存调用者的 32 寄存器 + PC。 */
typedef struct { long data[64]; } jmp_buf[1];
extern long __tri_syscall(long n, long a0, long a1, long a2, long a3, long a4, long a5);
#define setjmp(env) ((int)__tri_syscall(5100, (long)(env), 0, 0, 0, 0, 0))
void longjmp(jmp_buf, int);
#endif
