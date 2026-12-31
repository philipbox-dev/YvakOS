#ifndef YVAK_PTHREAD_H
#define YVAK_PTHREAD_H
#include <stddef.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
static inline int getpid (void) { return 1; }
typedef unsigned long pthread_t;
typedef struct { int lock; } pthread_mutex_t;
typedef struct { int seq; } pthread_cond_t;
typedef struct { int unused; } pthread_attr_t;
typedef struct { int unused; } pthread_mutexattr_t;
typedef struct { int unused; } pthread_condattr_t;
int pthread_mutex_init (pthread_mutex_t*, const pthread_mutexattr_t*);
int pthread_mutex_destroy (pthread_mutex_t*);
int pthread_mutex_lock (pthread_mutex_t*);
int pthread_mutex_unlock (pthread_mutex_t*);
int pthread_cond_init (pthread_cond_t*, const pthread_condattr_t*);
int pthread_cond_destroy (pthread_cond_t*);
int pthread_cond_signal (pthread_cond_t*);
int pthread_cond_broadcast (pthread_cond_t*);
int pthread_cond_wait (pthread_cond_t*, pthread_mutex_t*);
int pthread_cond_timedwait (pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
#ifdef __cplusplus
}
#endif
#endif
