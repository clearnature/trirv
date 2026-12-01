#ifndef PORT_TCC_ASSERT_H
#define PORT_TCC_ASSERT_H
void abort(void);
#define assert(x) ((x) ? (void)0 : abort())
#endif
