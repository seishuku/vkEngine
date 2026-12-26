#ifndef __THREADS_PTHREAD_H__
#define __THREADS_PTHREAD_H__

// Minimal C11 <threads.h> subset over pthreads, for macOS
#include <pthread.h>
#include <stdlib.h>
#include <stdint.h>

typedef pthread_t thrd_t;
typedef pthread_mutex_t mtx_t;
typedef pthread_cond_t cnd_t;
typedef int (*thrd_start_t)(void *);

enum { thrd_success=0, thrd_error=1, thrd_busy=2 };
enum { mtx_plain=0 };

typedef struct { thrd_start_t func; void *arg; } thrd_tramp_t;

static inline void *thrd_trampoline(void *p)
{
	thrd_tramp_t t=*(thrd_tramp_t *)p;
	free(p);
	return (void *)(intptr_t)t.func(t.arg);
}

static inline int thrd_create(thrd_t *thr, thrd_start_t func, void *arg)
{
	thrd_tramp_t *t=(thrd_tramp_t *)malloc(sizeof(thrd_tramp_t));

	if(!t)
		return thrd_error;

	t->func=func;
	t->arg=arg;

	if(pthread_create(thr, NULL, thrd_trampoline, t))
	{
		free(t);
		return thrd_error;
	}

	return thrd_success;
}

static inline int thrd_join(thrd_t thr, int *res)
{
	void *ret;

	if(pthread_join(thr, &ret))
		return thrd_error;

	if(res)
		*res=(int)(intptr_t)ret;

	return thrd_success;
}

#define THRD_RESULT(x) ((x)?thrd_error:thrd_success)
static inline int mtx_init(mtx_t *m, int type) { (void)type; return THRD_RESULT(pthread_mutex_init(m, NULL)); }
static inline int mtx_lock(mtx_t *m) { return THRD_RESULT(pthread_mutex_lock(m)); }
static inline int mtx_trylock(mtx_t *m) { return pthread_mutex_trylock(m)?thrd_busy:thrd_success; }
static inline int mtx_unlock(mtx_t *m) { return THRD_RESULT(pthread_mutex_unlock(m)); }
static inline void mtx_destroy(mtx_t *m) { pthread_mutex_destroy(m); }
static inline int cnd_init(cnd_t *c) { return THRD_RESULT(pthread_cond_init(c, NULL)); }
static inline int cnd_signal(cnd_t *c) { return THRD_RESULT(pthread_cond_signal(c)); }
static inline int cnd_broadcast(cnd_t *c) { return THRD_RESULT(pthread_cond_broadcast(c)); }
static inline int cnd_wait(cnd_t *c, mtx_t *m) { return THRD_RESULT(pthread_cond_wait(c, m)); }
static inline void cnd_destroy(cnd_t *c) { pthread_cond_destroy(c); }

#endif
