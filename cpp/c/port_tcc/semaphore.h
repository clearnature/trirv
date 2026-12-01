#ifndef PORT_TCC_SEMAPHORE_H
#define PORT_TCC_SEMAPHORE_H
typedef struct { int value; } sem_t;
int sem_init(sem_t *sem, int pshared, unsigned value);
int sem_wait(sem_t *sem);
int sem_post(sem_t *sem);
int sem_destroy(sem_t *sem);
#endif
