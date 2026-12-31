// Замена WelsThreadLib и crt_util_safe_x для ЫвакОС: декодер работает в один поток.
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "typedefs.h"
#include "WelsThreadLib.h"
#include "crt_util_safe_x.h"

WELS_THREAD_ERROR_CODE WelsMutexInit (WELS_MUTEX* m) { if (m) m->lock = 0; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsMutexLock (WELS_MUTEX* m) { if (m) m->lock = 1; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsMutexUnlock (WELS_MUTEX* m) { if (m) m->lock = 0; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsMutexDestroy (WELS_MUTEX* m) { (void)m; return WELS_THREAD_ERROR_OK; }

WELS_THREAD_ERROR_CODE WelsEventOpen (WELS_EVENT* e, const char* name) { (void)name; if (e) *e = NULL; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsEventClose (WELS_EVENT* e, const char* name) { (void)e; (void)name; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsEventSignal (WELS_EVENT* e, WELS_MUTEX* m, int* cond) { (void)e; (void)m; if (cond) *cond = 1; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsEventWait (WELS_EVENT* e, WELS_MUTEX* m, int& cond) { (void)e; (void)m; cond = 0; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsEventWaitWithTimeOut (WELS_EVENT* e, uint32_t ms, WELS_MUTEX* m) { (void)e; (void)ms; (void)m; return WELS_THREAD_ERROR_WAIT_TIMEOUT; }
WELS_THREAD_ERROR_CODE WelsMultipleEventsWaitSingleBlocking (uint32_t n, WELS_EVENT* list, WELS_MUTEX* m, int* cond) {
  (void)n; (void)list; (void)m; (void)cond;
  return WELS_THREAD_ERROR_WAIT_TIMEOUT;
}

WELS_THREAD_ERROR_CODE WelsThreadCreate (WELS_THREAD_HANDLE* th, LPWELS_THREAD_ROUTINE r, void* arg, WELS_THREAD_ATTR attr) {
  (void)th; (void)r; (void)arg; (void)attr;
  return WELS_THREAD_ERROR_GENERAL;
}
WELS_THREAD_ERROR_CODE WelsThreadSetName (const char* name) { (void)name; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_ERROR_CODE WelsThreadJoin (WELS_THREAD_HANDLE th) { (void)th; return WELS_THREAD_ERROR_OK; }
WELS_THREAD_HANDLE WelsThreadSelf() { return 0; }
void WelsSleep (uint32_t ms) { (void)ms; }
WELS_THREAD_ERROR_CODE WelsQueryLogicalProcessInfo (WelsLogicalProcessInfo* info) { if (info) info->ProcessorCount = 1; return WELS_THREAD_ERROR_OK; }

int32_t WelsSnprintf (char* buf, int32_t size, const char* fmt, ...) {
  va_list ap; va_start (ap, fmt);
  int n = vsnprintf (buf, (size_t)size, fmt, ap);
  va_end (ap);
  return n;
}
int32_t WelsVsnprintf (char* buf, int32_t size, const char* fmt, va_list ap) { return vsnprintf (buf, (size_t)size, fmt, ap); }

char* WelsStrncpy (char* dst, int32_t size, const char* src) {
  if (size <= 0) return dst;
  size_t n = strlen (src);
  if (n > (size_t) (size - 1)) n = (size_t) (size - 1);
  memcpy (dst, src, n);
  dst[n] = 0;
  return dst;
}

char* WelsStrcat (char* dst, uint32_t size, const char* src) {
  size_t have = strlen (dst);
  if (have + 1 >= size) return dst;
  WelsStrncpy (dst + have, (int32_t) (size - have), src);
  return dst;
}

WelsFileHandle* WelsFopen (const char* name, const char* mode) { (void)name; (void)mode; return NULL; }
int32_t WelsFclose (WelsFileHandle* f) { (void)f; return 0; }
int32_t WelsFread (void* buf, int32_t size, int32_t count, WelsFileHandle* f) { (void)buf; (void)size; (void)count; (void)f; return 0; }
int32_t WelsFwrite (const void* buf, int32_t size, int32_t count, WelsFileHandle* f) { (void)buf; (void)size; (void)count; (void)f; return 0; }
int32_t WelsFseek (WelsFileHandle* f, int32_t off, int32_t origin) { (void)f; (void)off; (void)origin; return 0; }
int32_t WelsFflush (WelsFileHandle* f) { (void)f; return 0; }

int32_t WelsGetTimeOfDay (SWelsTime* tp) { if (tp) { tp->time = 0; tp->millitm = 0; } return 0; }
int32_t WelsStrftime (char* buf, int32_t size, const char* fmt, const SWelsTime* tp) {
  (void)fmt; (void)tp;
  if (size > 0) buf[0] = 0;
  return 0;
}
uint16_t WelsGetMillisecond (const SWelsTime* tp) { return tp ? tp->millitm : 0; }

extern "C" {
int pthread_mutex_init (pthread_mutex_t* m, const pthread_mutexattr_t*) { if (m) m->lock = 0; return 0; }
int pthread_mutex_destroy (pthread_mutex_t*) { return 0; }
int pthread_mutex_lock (pthread_mutex_t* m) { if (m) m->lock = 1; return 0; }
int pthread_mutex_unlock (pthread_mutex_t* m) { if (m) m->lock = 0; return 0; }
int pthread_cond_init (pthread_cond_t* c, const pthread_condattr_t*) { if (c) c->seq = 0; return 0; }
int pthread_cond_destroy (pthread_cond_t*) { return 0; }
int pthread_cond_signal (pthread_cond_t*) { return 0; }
int pthread_cond_broadcast (pthread_cond_t*) { return 0; }
int pthread_cond_wait (pthread_cond_t*, pthread_mutex_t*) { return 0; }
int pthread_cond_timedwait (pthread_cond_t*, pthread_mutex_t*, const struct timespec*) { return 110; }
int sem_post (sem_t* s) { if (s) s->count++; return 0; }
int sem_wait (sem_t* s) { if (s && s->count > 0) s->count--; return 0; }
int sem_timedwait (sem_t* s, const struct timespec*) { return s && s->count > 0 ? (s->count--, 0) : -1; }
}

// Кодировщик делит кадр на полосы по корню: в ядре математика без библиотеки.
extern "C" float sqrtf (float x) {
  float r;
  __asm__ ("sqrtss %1, %0" : "=x" (r) : "x" (x));
  return r;
}
