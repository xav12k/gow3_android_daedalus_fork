/* Linux pthread-backed opaque PS4 mutex handles. No guest threads yet. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>
#include <stdatomic.h>
#include <sched.h>
typedef struct { int type, protocol, ceiling; } GuestAttr;
typedef struct { pthread_mutex_t native; } GuestMutex;
static size_t created, locks, unlocks;
static int32_t orbis_error(int e) {
    if (!e) return 0;
    unsigned code;
    switch (e) {
    case EPERM: code=1; break;
    case ENOMEM: code=12; break;
    case EBUSY: code=16; break;
    case EINVAL: code=22; break;
    case EAGAIN: code=35; break;
    case EDEADLK: code=11; break;
    default: fprintf(stderr, "STOP: unmapped host pthread error %d\n", e); exit(21);
    }
    return (int32_t)(UINT32_C(0x80020000) | code);
}
static ABI int32_t attr_init(GuestAttr **out) {
    if (!out) return orbis_error(EINVAL);
    GuestAttr *attr = malloc(sizeof(*attr));
    if (!attr) return orbis_error(ENOMEM);
    *attr = (GuestAttr){.type = 1}; *out = attr; return 0;
}
static ABI int32_t attr_type(GuestAttr **attr, int type) {
    if (!attr || !*attr || type < 1 || type > 4) return orbis_error(EINVAL);
    (*attr)->type = type; return 0;
}
/* Priority protocols need a PS4 scheduler; the value is validated and recorded only. */
static ABI int32_t attr_protocol(GuestAttr **attr, int protocol) {
    if (!attr || !*attr || protocol < 0 || protocol > 2) return orbis_error(EINVAL);
    (*attr)->protocol = protocol; return 0;
}
static ABI int32_t attr_ceiling(GuestAttr **attr, int ceiling) {
    if (!attr || !*attr) return orbis_error(EINVAL);
    (*attr)->ceiling = ceiling; return 0;
}
/* "Process shared" means nothing with one process. */
static ABI int32_t attr_shared(GuestAttr **attr, int shared) { return !attr || !*attr || shared ? orbis_error(EINVAL) : 0; }
static int32_t attr_read(GuestAttr **attr, int *out, int value) {
    if (!attr || !*attr || !out) return orbis_error(EINVAL);
    *out = value; return 0;
}
static ABI int32_t attr_get_type(GuestAttr **attr, int *out) { return attr_read(attr, out, attr && *attr ? (*attr)->type : 0); }
static ABI int32_t attr_get_protocol(GuestAttr **attr, int *out) { return attr_read(attr, out, attr && *attr ? (*attr)->protocol : 0); }
static ABI int32_t attr_get_ceiling(GuestAttr **attr, int *out) { return attr_read(attr, out, attr && *attr ? (*attr)->ceiling : 0); }
static ABI int32_t attr_get_shared(GuestAttr **attr, int *out) { return attr_read(attr, out, 0); }
static ABI int32_t attr_destroy(GuestAttr **attr) {
    if (!attr || !*attr) return orbis_error(EINVAL);
    free(*attr); *attr = NULL; return 0;
}
static ABI int32_t mutex_init(GuestMutex **out, GuestAttr **attr, const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return orbis_error(EINVAL);
    int type = attr ? (*attr)->type : 1;
    if (type < 1 || type > 4) return orbis_error(EINVAL);
    GuestMutex *mutex = malloc(sizeof(*mutex));
    if (!mutex) return orbis_error(ENOMEM);
    pthread_mutexattr_t native_attr;
    int e = pthread_mutexattr_init(&native_attr);
    if (e) { free(mutex); return orbis_error(e); }
    int native_type = type == 2 ? PTHREAD_MUTEX_RECURSIVE : type == 3 ? PTHREAD_MUTEX_NORMAL : PTHREAD_MUTEX_ERRORCHECK;
    e = pthread_mutexattr_settype(&native_attr, native_type);
    if (!e) e = pthread_mutex_init(&mutex->native, &native_attr);
    pthread_mutexattr_destroy(&native_attr);
    if (e) { free(mutex); return orbis_error(e); }
    *out = mutex; ++created; return 0;
}
static pthread_mutex_t static_init = PTHREAD_MUTEX_INITIALIZER;
/* Games keep handles in packed structures: x86 reads them at any address, while an ordered ARM64
 * access faults (SIGBUS) when it is not aligned. Those handles are read under the lock that also
 * covers their creation. */
static uintptr_t handle_load(const void *handle) {
    if (!((uintptr_t)handle & (sizeof(uintptr_t)-1))) return __atomic_load_n((const uintptr_t *)handle, __ATOMIC_ACQUIRE);
    uintptr_t value;
    pthread_mutex_lock(&static_init);
    memcpy(&value, handle, sizeof(value));
    pthread_mutex_unlock(&static_init);
    return value;
}
/* Called with static_init held. */
static void handle_store(void *handle, const void *object) {
    if (!((uintptr_t)handle & (sizeof(uintptr_t)-1))) __atomic_store_n((uintptr_t *)handle, (uintptr_t)object, __ATOMIC_RELEASE);
    else { uintptr_t value=(uintptr_t)object; __atomic_thread_fence(__ATOMIC_RELEASE); memcpy(handle, &value, sizeof(value)); }
}
/* Statically initialized handles (0/1) are created once, even under contention. */
static int32_t ensure_mutex(GuestMutex **mutex) {
    if (!mutex) return orbis_error(EINVAL);
    uintptr_t value = handle_load(mutex);
    if (value == 2) return orbis_error(EINVAL);
    if (value >= 2) return 0;
    pthread_mutex_lock(&static_init);
    int32_t e = 0;
    if ((uintptr_t)*mutex < 2) {
        GuestMutex *created_mutex = NULL;
        e = mutex_init(&created_mutex, NULL, NULL);
        if (!e) handle_store(mutex, created_mutex);
    }
    pthread_mutex_unlock(&static_init);
    return e;
}
static ABI int32_t mutex_lock(GuestMutex **mutex) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    e = orbis_error(pthread_mutex_lock(&(*mutex)->native));
    if (!e) ++locks;
    return e;
}
static ABI int32_t mutex_trylock(GuestMutex **mutex) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    e = orbis_error(pthread_mutex_trylock(&(*mutex)->native));
    if (!e) ++locks;
    return e;
}
static ABI int32_t mutex_unlock(GuestMutex **mutex) {
    if (!mutex || (uintptr_t)*mutex == 2) return orbis_error(EINVAL);
    if ((uintptr_t)*mutex < 2) return orbis_error(EPERM);
    int32_t e = orbis_error(pthread_mutex_unlock(&(*mutex)->native));
    if (!e) ++unlocks;
    return e;
}
static ABI int32_t mutex_destroy(GuestMutex **mutex) {
    if (!mutex || (uintptr_t)*mutex == 2) return orbis_error(EINVAL);
    if ((uintptr_t)*mutex < 2) return 0;
    int e = pthread_mutex_destroy(&(*mutex)->native);
    if (!e) { free(*mutex); *mutex = (GuestMutex *)(uintptr_t)2; }
    return orbis_error(e);
}
static int deadline_after(clockid_t clock, struct timespec *end, uint64_t usec) {
    if (clock_gettime(clock, end)) return errno;
    uint64_t ns = (uint64_t)end->tv_nsec + (usec % 1000000) * 1000;
    end->tv_sec += (time_t)(usec / 1000000 + ns / 1000000000);
    end->tv_nsec = (long)(ns % 1000000000);
    return 0;
}
static int32_t timed_error(int e) { return e == ETIMEDOUT ? (int32_t)UINT32_C(0x8002003c) : orbis_error(e); }
static ABI int32_t mutex_timedlock(GuestMutex **mutex, uint32_t usec) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    struct timespec end;
    if (deadline_after(CLOCK_REALTIME, &end, usec)) return orbis_error(EINVAL);
    e = timed_error(pthread_mutex_timedlock(&(*mutex)->native, &end));
    if (!e) ++locks;
    return e;
}
/* Condition variables: opaque handles over host pthread_cond, sharing the host mutex behind
 * GuestMutex. Their clock is CLOCK_REALTIME, FreeBSD's default, unless an attribute says
 * CLOCK_MONOTONIC (winpthreads has only the first). */
typedef struct { int32_t clock, shared; } GuestCondAttr;
typedef struct { pthread_cond_t native; clockid_t clock; } GuestCond;
static size_t conds, waits, wakeups;
static int monotonic_clock(int32_t id) { return id == 4 || id == 5 || id == 7 || id == 8 || id == 11 || id == 12; }
static ABI int32_t cond_init(GuestCond **out, GuestCondAttr **attr, const char *name) {
    (void)name;
    if (!out) return orbis_error(EINVAL);
    GuestCond *c = malloc(sizeof(*c));
    if (!c) return orbis_error(ENOMEM);
    c->clock = CLOCK_REALTIME;
    pthread_condattr_t native_attr;
    int e = pthread_condattr_init(&native_attr);
    if (e) { free(c); return orbis_error(e); }
#ifndef _WIN32
    if (attr && *attr && monotonic_clock((*attr)->clock)) {
        c->clock = CLOCK_MONOTONIC;
        e = pthread_condattr_setclock(&native_attr, c->clock);
    }
#endif
    if (!e) e = pthread_cond_init(&c->native, &native_attr);
    pthread_condattr_destroy(&native_attr);
    if (e) { free(c); return orbis_error(e); }
    *out = c; ++conds; return 0;
}
static int32_t ensure_cond(GuestCond **cond) {
    if (!cond) return orbis_error(EINVAL);
    if (handle_load(cond) >= 2) return 0;
    pthread_mutex_lock(&static_init);
    int32_t e = 0;
    if ((uintptr_t)*cond < 2) {
        GuestCond *c = NULL;
        e = cond_init(&c, NULL, NULL);
        if (!e) handle_store(cond, c);
    }
    pthread_mutex_unlock(&static_init);
    return e;
}
static ABI int32_t cond_destroy(GuestCond **cond) {
    if (!cond) return orbis_error(EINVAL);
    if ((uintptr_t)*cond < 2) return 0;
    int e = pthread_cond_destroy(&(*cond)->native);
    if (!e) { free(*cond); *cond = NULL; }
    return orbis_error(e);
}
/* Who waits on a condition now, for runtime_cond_wake_all(): a place per waiting thread. The lowest bit is set while that
 * function uses the condition; the waiter does not go on (and nobody destroys the condition) before it is gone. */
enum { WAITERS=512 };
static _Atomic uintptr_t waiters[WAITERS];
static _Atomic uintptr_t *waiter_place(void) {
    static atomic_uint taken;
    static _Thread_local _Atomic uintptr_t *place;
    static _Thread_local int asked;
    if (!asked) {
        asked=1;
        const unsigned number=atomic_fetch_add(&taken,1);
        if (number<WAITERS) place=&waiters[number];
    }
    return place;
}
static int native_wait(GuestCond *cond, GuestMutex *mutex, const struct timespec *end) {
    _Atomic uintptr_t *place=waiter_place();
    if (place) atomic_store(place,(uintptr_t)cond);
    const int e=end ? pthread_cond_timedwait(&cond->native,&mutex->native,end) : pthread_cond_wait(&cond->native,&mutex->native);
    for (uintptr_t mine=(uintptr_t)cond; place && !atomic_compare_exchange_weak(place,&mine,0); mine=(uintptr_t)cond) sched_yield();
    return e;
}
unsigned runtime_cond_wake_all(void) {
    unsigned count=0;
    for (unsigned i=0;i<WAITERS;++i) {
        uintptr_t cond=atomic_load(&waiters[i]);
        if (!cond || (cond & 1) || !atomic_compare_exchange_strong(&waiters[i],&cond,cond | 1)) continue;
        if (!pthread_cond_broadcast(&((GuestCond *)cond)->native)) ++count;
        atomic_store(&waiters[i],cond);
    }
    return count;
}
static ABI int32_t cond_wait(GuestCond **cond, GuestMutex **mutex) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    if (!mutex || (uintptr_t)*mutex < 3) return orbis_error(EINVAL);
    ++waits;
    return orbis_error(native_wait(*cond, *mutex, NULL));
}
static int32_t cond_wait_until(GuestCond **cond, GuestMutex **mutex, const struct timespec *end) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    if (!mutex || (uintptr_t)*mutex < 3 || !end) return orbis_error(EINVAL);
    ++waits;
    return timed_error(native_wait(*cond, *mutex, end));
}
static ABI int32_t cond_timedwait(GuestCond **cond, GuestMutex **mutex, uint32_t usec) {
    struct timespec end;
    int32_t e = ensure_cond(cond);
    if (e) return e;
    if (deadline_after((*cond)->clock, &end, usec)) return orbis_error(EINVAL);
    return cond_wait_until(cond, mutex, &end);
}
static ABI int32_t cond_signal(GuestCond **cond) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    ++wakeups; return orbis_error(pthread_cond_signal(&(*cond)->native));
}
static ABI int32_t cond_broadcast(GuestCond **cond) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    ++wakeups; return orbis_error(pthread_cond_broadcast(&(*cond)->native));
}
/* Wakes one named thread: all wake, and the others wait again (waits may wake spuriously). */
static ABI int32_t cond_signal_to(GuestCond **cond, void *thread) { return thread ? cond_broadcast(cond) : cond_signal(cond); }
/* PS4 struct timespec is {int64 sec, int64 nsec}, identical to Linux x86-64. */
typedef struct { int64_t sec, nsec; } GuestTimespec;
static ABI int32_t cond_abs_timedwait(GuestCond **cond, GuestMutex **mutex, const GuestTimespec *abs) {
    if (!abs || abs->nsec < 0 || abs->nsec >= 1000000000) return orbis_error(EINVAL);
    struct timespec end = {.tv_sec = (time_t)abs->sec, .tv_nsec = (long)abs->nsec};
    return cond_wait_until(cond, mutex, &end);
}
static ABI int32_t mutex_abs_timedlock(GuestMutex **mutex, const GuestTimespec *abs) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    e = pthread_mutex_trylock(&(*mutex)->native);
    if (e == EBUSY) { /* an available mutex ignores the deadline, even a bad one */
        if (!abs || abs->nsec < 0 || abs->nsec >= 1000000000) return orbis_error(EINVAL);
        struct timespec end = {.tv_sec = (time_t)abs->sec, .tv_nsec = (long)abs->nsec};
        e = pthread_mutex_timedlock(&(*mutex)->native, &end);
    }
    if (!e) ++locks;
    return timed_error(e);
}
/* POSIX pthread APIs return positive guest errno values, unlike scePthread. */
static int32_t posix_result(int32_t result) { return result ? (int32_t)((uint32_t)result & 0xffff) : 0; }
static ABI int32_t posix_attr_init(GuestAttr **out) { return posix_result(attr_init(out)); }
static ABI int32_t posix_attr_type(GuestAttr **attr,int type) { return posix_result(attr_type(attr,type)); }
static ABI int32_t posix_attr_destroy(GuestAttr **attr) { return posix_result(attr_destroy(attr)); }
static ABI int32_t posix_mutex_init(GuestMutex **out,GuestAttr **attr) { return posix_result(mutex_init(out,attr,NULL)); }
static ABI int32_t posix_mutex_destroy(GuestMutex **m) { return posix_result(mutex_destroy(m)); }
static ABI int32_t posix_mutex_lock(GuestMutex **m) { return posix_result(mutex_lock(m)); }
static ABI int32_t posix_mutex_trylock(GuestMutex **m) { return posix_result(mutex_trylock(m)); }
static ABI int32_t posix_mutex_unlock(GuestMutex **m) { return posix_result(mutex_unlock(m)); }
static ABI int32_t posix_cond_init(GuestCond **c, GuestCondAttr **a) { return posix_result(cond_init(c, a, NULL)); }
static ABI int32_t posix_cond_destroy(GuestCond **c) { return posix_result(cond_destroy(c)); }
static ABI int32_t posix_cond_wait(GuestCond **c, GuestMutex **m) { return posix_result(cond_wait(c, m)); }
static ABI int32_t posix_cond_timedwait(GuestCond **c, GuestMutex **m, const GuestTimespec *t) { return posix_result(cond_abs_timedwait(c, m, t)); }
static ABI int32_t posix_cond_signal(GuestCond **c) { return posix_result(cond_signal(c)); }
static ABI int32_t posix_cond_broadcast(GuestCond **c) { return posix_result(cond_broadcast(c)); }
static ABI int32_t condattr_init(GuestCondAttr **attr) {
    if (!attr) return (int32_t)0x80020016; /* EINVAL */
    *attr=calloc(1,sizeof(**attr));
    return *attr ? 0 : (int32_t)0x8002000C; /* ENOMEM */
}
static ABI int32_t condattr_destroy(GuestCondAttr **attr) {
    if (!attr || !*attr) return (int32_t)0x80020016;
    free(*attr); *attr=NULL; return 0;
}
static ABI int32_t condattr_set_clock(GuestCondAttr **attr, int32_t clock) {
    if (!attr || !*attr || (clock && !monotonic_clock(clock) && clock!=9 && clock!=10 && clock!=13)) return orbis_error(EINVAL);
    (*attr)->clock=clock; return 0;
}
static ABI int32_t condattr_get_clock(GuestCondAttr **attr, int32_t *clock) {
    if (!attr || !*attr || !clock) return orbis_error(EINVAL);
    *clock=(*attr)->clock; return 0;
}
static ABI int32_t condattr_set_shared(GuestCondAttr **attr, int32_t shared) { return !attr || !*attr || shared ? orbis_error(EINVAL) : 0; }
static ABI int32_t condattr_get_shared(GuestCondAttr **attr, int32_t *shared) {
    if (!attr || !*attr || !shared) return orbis_error(EINVAL);
    *shared=0; return 0;
}
static ABI int32_t posix_mutex_timedlock(GuestMutex **m, const GuestTimespec *t) { return posix_result(mutex_abs_timedlock(m,t)); }
static ABI int32_t posix_mutex_reltimedlock(GuestMutex **m, uint32_t usec) { return posix_result(mutex_timedlock(m,usec)); }
static ABI int32_t set_name(void **object, const char *name) { (void)object; (void)name; return 0; }
static ABI int32_t posix_attr_ceiling(GuestAttr **a,int v) { return posix_result(attr_ceiling(a,v)); }
static ABI int32_t posix_attr_protocol(GuestAttr **a,int v) { return posix_result(attr_protocol(a,v)); }
static ABI int32_t posix_attr_shared(GuestAttr **a,int v) { return posix_result(attr_shared(a,v)); }
static ABI int32_t posix_attr_get_type(GuestAttr **a,int *v) { return posix_result(attr_get_type(a,v)); }
static ABI int32_t posix_attr_get_protocol(GuestAttr **a,int *v) { return posix_result(attr_get_protocol(a,v)); }
static ABI int32_t posix_attr_get_ceiling(GuestAttr **a,int *v) { return posix_result(attr_get_ceiling(a,v)); }
static ABI int32_t posix_attr_get_shared(GuestAttr **a,int *v) { return posix_result(attr_get_shared(a,v)); }
static ABI int32_t posix_cond_reltimedwait(GuestCond **c,GuestMutex **m,uint32_t usec) { return posix_result(cond_timedwait(c,m,usec)); }
static ABI int32_t posix_cond_signal_to(GuestCond **c,void *thread) { return posix_result(cond_signal_to(c,thread)); }
static ABI int32_t posix_condattr_init(GuestCondAttr **a) { return posix_result(condattr_init(a)); }
static ABI int32_t posix_condattr_destroy(GuestCondAttr **a) { return posix_result(condattr_destroy(a)); }
static ABI int32_t posix_condattr_set_clock(GuestCondAttr **a,int32_t v) { return posix_result(condattr_set_clock(a,v)); }
static ABI int32_t posix_condattr_get_clock(GuestCondAttr **a,int32_t *v) { return posix_result(condattr_get_clock(a,v)); }
static ABI int32_t posix_condattr_set_shared(GuestCondAttr **a,int32_t v) { return posix_result(condattr_set_shared(a,v)); }
static ABI int32_t posix_condattr_get_shared(GuestCondAttr **a,int32_t *v) { return posix_result(condattr_get_shared(a,v)); }
static const RuntimeExport exports[]={
    {"scePthreadMutexInitForInternalLibc",mutex_init}, {"scePthreadMutexattrInitForInternalLibc",attr_init},
    {"scePthreadMutexattrGettype",attr_get_type}, {"scePthreadMutexattrGetprotocol",attr_get_protocol},
    {"scePthreadMutexattrGetprioceiling",attr_get_ceiling}, {"scePthreadMutexattrSetprioceiling",attr_ceiling},
    {"scePthreadMutexattrGetpshared",attr_get_shared}, {"scePthreadMutexattrSetpshared",attr_shared},
    {"scePthreadCondSignalto",cond_signal_to},
    {"scePthreadCondattrSetclock",condattr_set_clock}, {"scePthreadCondattrGetclock",condattr_get_clock},
    {"scePthreadCondattrSetpshared",condattr_set_shared}, {"scePthreadCondattrGetpshared",condattr_get_shared},
    {"pthread_mutex_timedlock",posix_mutex_timedlock}, {"pthread_mutex_reltimedlock_np",posix_mutex_reltimedlock},
    {"pthread_mutex_setname_np",set_name}, {"pthread_cond_setname_np",set_name},
    {"pthread_mutexattr_gettype",posix_attr_get_type},
    {"pthread_mutexattr_getprotocol",posix_attr_get_protocol}, {"pthread_mutexattr_setprotocol",posix_attr_protocol},
    {"pthread_mutexattr_getprioceiling",posix_attr_get_ceiling}, {"pthread_mutexattr_setprioceiling",posix_attr_ceiling},
    {"pthread_mutexattr_getpshared",posix_attr_get_shared}, {"pthread_mutexattr_setpshared",posix_attr_shared},
    {"pthread_cond_reltimedwait_np",posix_cond_reltimedwait}, {"pthread_cond_signalto_np",posix_cond_signal_to},
    {"pthread_condattr_init",posix_condattr_init}, {"pthread_condattr_destroy",posix_condattr_destroy},
    {"pthread_condattr_setclock",posix_condattr_set_clock}, {"pthread_condattr_getclock",posix_condattr_get_clock},
    {"pthread_condattr_setpshared",posix_condattr_set_shared}, {"pthread_condattr_getpshared",posix_condattr_get_shared},
};
uintptr_t runtime_mutex_resolve(const char *name) {
    if (!strcmp(name,"m5-2bsNfv7s#libkernel")) return (uintptr_t)condattr_init;
    if (!strcmp(name,"waPcxYiR3WA#libkernel")) return (uintptr_t)condattr_destroy;
    if (!strcmp(name,"0TyVk4MSLt0#libkernel")) return (uintptr_t)posix_cond_init;
    if (!strcmp(name,"RXXqi4CtF8w#libkernel")) return (uintptr_t)posix_cond_destroy;
    if (!strcmp(name,"Op8TBGY5KHg#libkernel")) return (uintptr_t)posix_cond_wait;
    if (!strcmp(name,"27bAgiJmOh0#libkernel")) return (uintptr_t)posix_cond_timedwait;
    if (!strcmp(name,"2MOy+rUfuhQ#libkernel")) return (uintptr_t)posix_cond_signal;
    if (!strcmp(name,"mkx2fVhNMsg#libkernel")) return (uintptr_t)posix_cond_broadcast;
    if (!strcmp(name,"2Tb92quprl0#libkernel")) return (uintptr_t)cond_init;
    if (!strcmp(name,"g+PZd2hiacg#libkernel")) return (uintptr_t)cond_destroy;
    if (!strcmp(name,"WKAXJ4XBPQ4#libkernel")) return (uintptr_t)cond_wait;
    if (!strcmp(name,"BmMjYxmew1w#libkernel")) return (uintptr_t)cond_timedwait;
    if (!strcmp(name,"kDh-NfxgMtE#libkernel")) return (uintptr_t)cond_signal;
    if (!strcmp(name,"JGgj7Uvrl+A#libkernel")) return (uintptr_t)cond_broadcast;
    if (!strcmp(name,"IafI2PxcPnQ#libkernel")) return (uintptr_t)mutex_timedlock;
    if (!strcmp(name,"dQHWEsJtoE4#libkernel")) return (uintptr_t)posix_attr_init;
    if (!strcmp(name,"mDmgMOGVUqg#libkernel")) return (uintptr_t)posix_attr_type;
    if (!strcmp(name,"HF7lK46xzjY#libkernel")) return (uintptr_t)posix_attr_destroy;
    if (!strcmp(name,"ttHNfU+qDBU#libkernel")) return (uintptr_t)posix_mutex_init;
    if (!strcmp(name,"ltCfaGr2JGE#libkernel")) return (uintptr_t)posix_mutex_destroy;
    if (!strcmp(name,"7H0iTOciTLo#libkernel")) return (uintptr_t)posix_mutex_lock;
    if (!strcmp(name,"K-jXhbt2gn4#libkernel")) return (uintptr_t)posix_mutex_trylock;
    if (!strcmp(name,"2Z+PpY6CaJg#libkernel")) return (uintptr_t)posix_mutex_unlock;
    if (!strcmp(name, "F8bUHwAG284#libkernel")) return (uintptr_t)attr_init;
    if (!strcmp(name, "iMp8QpE+XO4#libkernel")) return (uintptr_t)attr_type;
    if (!strcmp(name, "smWEktiyyG0#libkernel")) return (uintptr_t)attr_destroy;
    if (!strcmp(name, "1FGvU0i9saQ#libkernel")) return (uintptr_t)attr_protocol;
    if (!strcmp(name, "cmo1RIYva9o#libkernel")) return (uintptr_t)mutex_init;
    if (!strcmp(name, "9UK1vLZQft4#libkernel")) return (uintptr_t)mutex_lock;
    if (!strcmp(name, "upoVrzMHFeE#libkernel")) return (uintptr_t)mutex_trylock;
    if (!strcmp(name, "tn3VlD0hG60#libkernel")) return (uintptr_t)mutex_unlock;
    if (!strcmp(name, "2Of0f+3mhhE#libkernel")) return (uintptr_t)mutex_destroy;
    return RUNTIME_LOOKUP(exports,name);
}
void runtime_mutex_report(void) {
    printf("Runtime: mutexes created=%zu, locks=%zu, unlocks=%zu\n", created, locks, unlocks);
    printf("Runtime: condition variables created=%zu, waits=%zu, wakeups=%zu\n", conds, waits, wakeups);
}

