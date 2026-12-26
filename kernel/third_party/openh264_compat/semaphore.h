#ifndef YVAK_SEMAPHORE_H
#define YVAK_SEMAPHORE_H
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { int count; } sem_t;
int sem_post (sem_t*);
int sem_wait (sem_t*);
int sem_timedwait (sem_t*, const struct timespec*);
#ifdef __cplusplus
}
#endif
#endif
