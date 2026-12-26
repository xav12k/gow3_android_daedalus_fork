/* Linux rwlocks behind PS4 pointer-to-handle ABI. The registry protects
   lifetime, static initialization and ownership; waiting happens outside it. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
typedef struct Holder {
    pthread_t thread;
    unsigned readers, writer, pending;
    struct Holder *next;
} Holder;
typedef struct Rwlock {
    pthread_rwlock_t native;
    Holder *holders;
    unsigned inflight;
    struct Rwlock *next;
} Rwlock;
typedef struct { int64_t seconds, nanoseconds; } GuestTime;
static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static Rwlock *registry;
static size_t created, reads, writes, unlocks, elsewhere;
static int32_t error(int e) {
    if (!e) return 0;
    unsigned code;
    switch(e) {
    case EPERM: code=1; break;
    case EDEADLK: code=11; break;
    case ENOMEM: code=12; break;
    case EBUSY: code=16; break;
    case EINVAL: code=22; break;
    case EAGAIN: code=35; break;
    case ETIMEDOUT: code=60; break;
    default: fprintf(stderr,"STOP: unmapped rwlock error %d\n",e); exit(21);
    }
    return (int32_t)(UINT32_C(0x80020000)|code);
}
/* All helpers ending in _locked require registry_lock. A found lock moves to the front: the busy ones, made at the start of the
 * game, sat behind every one made since, and every thread walks past them (SpartanPort 201a00f, by Jgamrot). */
static Rwlock *find_locked(Rwlock *handle) {
    for (Rwlock **link=&registry; *link; link=&(*link)->next) {
        Rwlock *const r=*link;
        if (r!=handle) continue;
        if (link!=&registry) { *link=r->next; r->next=registry; registry=r; }
        return r;
    }
    return NULL;
}
static int create_locked(Rwlock **out) {
    Rwlock *r=calloc(1,sizeof(*r));
    if (!r) return ENOMEM;
    int e=pthread_rwlock_init(&r->native,NULL);
    if (e) { free(r); return e; }
    r->next=registry; registry=r; *out=r; ++created; return 0;
}
/* An attribute holds only "process shared", which means nothing with one process. */
static ABI int32_t rw_init(Rwlock **out, void *const *attr, const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return error(EINVAL);
    pthread_mutex_lock(&registry_lock);
    /* POSIX allows uninitialized storage, so never read *out during init. */
    int e=create_locked(out);
    pthread_mutex_unlock(&registry_lock); return error(e);
}
static void prune_locked(Rwlock *r, Holder *h) {
    if (h->readers || h->writer || h->pending) return;
    Holder **link=&r->holders;
    while (*link!=h) link=&(*link)->next;
    *link=h->next; free(h);
}
enum Operation { READ, WRITE, TRY_READ, TRY_WRITE, TIMED_READ, TIMED_WRITE };
static int32_t acquire(Rwlock **handle, enum Operation op, const GuestTime *time) {
    if (!handle) return error(EINVAL);
    int writer=op==WRITE || op==TRY_WRITE || op==TIMED_WRITE;
    int attempt=op==TRY_READ || op==TRY_WRITE;
    int timed=op==TIMED_READ || op==TIMED_WRITE;
    pthread_mutex_lock(&registry_lock);
    int e=0;
    if (!*handle) e=create_locked(handle);
    Rwlock *r=e ? NULL : find_locked(*handle);
    if (!r) { pthread_mutex_unlock(&registry_lock); return error(e ? e : EINVAL); }
    Holder *h=r->holders;
    while (h && !pthread_equal(h->thread,pthread_self())) h=h->next;
    if (h && (h->writer || (writer && h->readers))) {
        pthread_mutex_unlock(&registry_lock); return error(attempt ? EBUSY : EDEADLK);
    }
    if (h && h->readers==UINT_MAX) { pthread_mutex_unlock(&registry_lock); return error(EAGAIN); }
    if (!h) {
        h=calloc(1,sizeof(*h));
        if (!h) { pthread_mutex_unlock(&registry_lock); return error(ENOMEM); }
        h->thread=pthread_self(); h->next=r->holders; r->holders=h;
    }
    ++r->inflight; ++h->pending;
    pthread_mutex_unlock(&registry_lock);
    /* Timed operations first try the lock, matching POSIX timeout validation. */
    if (attempt || timed) e=writer ? pthread_rwlock_trywrlock(&r->native) : pthread_rwlock_tryrdlock(&r->native);
    else e=writer ? pthread_rwlock_wrlock(&r->native) : pthread_rwlock_rdlock(&r->native);
    if (timed && e==EBUSY) {
        if (!time || time->nanoseconds<0 || time->nanoseconds>=1000000000) e=EINVAL;
        else {
            struct timespec deadline={.tv_sec=(time_t)time->seconds,.tv_nsec=(long)time->nanoseconds};
            e=writer ? pthread_rwlock_timedwrlock(&r->native,&deadline) : pthread_rwlock_timedrdlock(&r->native,&deadline);
        }
    }
    pthread_mutex_lock(&registry_lock);
    --r->inflight; --h->pending;
    if (!e) {
        if (writer) { h->writer=1; ++writes; }
        else { ++h->readers; ++reads; }
    }
    prune_locked(r,h);
    pthread_mutex_unlock(&registry_lock); return error(e);
}
static ABI int32_t rw_read(Rwlock **r) { return acquire(r,READ,NULL); }
static ABI int32_t rw_write(Rwlock **r) { return acquire(r,WRITE,NULL); }
static ABI int32_t rw_tryread(Rwlock **r) { return acquire(r,TRY_READ,NULL); }
static ABI int32_t rw_trywrite(Rwlock **r) { return acquire(r,TRY_WRITE,NULL); }
/* scePthreadRwlockTimed* take microseconds from now, pthread_rwlock_timed* a point in time. */
static GuestTime after(uint32_t usec) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME,&now);
    const uint64_t ns=(uint64_t)now.tv_nsec+(uint64_t)usec*1000;
    return (GuestTime){(int64_t)now.tv_sec+(int64_t)(ns/1000000000),(int64_t)(ns%1000000000)};
}
static ABI int32_t rw_timedread(Rwlock **r,uint32_t usec) { const GuestTime t=after(usec); return acquire(r,TIMED_READ,&t); }
static ABI int32_t rw_timedwrite(Rwlock **r,uint32_t usec) { const GuestTime t=after(usec); return acquire(r,TIMED_WRITE,&t); }
static ABI int32_t rw_unlock(Rwlock **handle) {
    if (!handle) return error(EINVAL);
    pthread_mutex_lock(&registry_lock);
    Rwlock *r=find_locked(*handle);
    if (!r) { pthread_mutex_unlock(&registry_lock); return error(EINVAL); }
    Holder *h=r->holders;
    while (h && !pthread_equal(h->thread,pthread_self())) h=h->next;
    /* A lock for reading may be given back by another thread than the one that took it, as on the console: only the owner
     * of a lock for writing is checked there. Refusing it would leave the lock taken for good. */
    if (!h || (!h->readers && !h->writer)) {
        for (h=r->holders;h && !h->readers;) h=h->next;
        if (h) ++elsewhere;
    }
    if (!h || (!h->readers && !h->writer)) { pthread_mutex_unlock(&registry_lock); return error(EPERM); }
    int e=pthread_rwlock_unlock(&r->native);
    if (!e) { if (h->writer) h->writer=0; else --h->readers; ++unlocks; }
    prune_locked(r,h);
    pthread_mutex_unlock(&registry_lock); return error(e);
}
static ABI int32_t rw_destroy(Rwlock **handle) {
    if (!handle) return error(EINVAL);
    pthread_mutex_lock(&registry_lock);
    if (!*handle) { pthread_mutex_unlock(&registry_lock); return 0; }
    Rwlock *r=find_locked(*handle);
    if (!r) { pthread_mutex_unlock(&registry_lock); return error(EINVAL); }
    if (r->inflight || r->holders) { pthread_mutex_unlock(&registry_lock); return error(EBUSY); }
    int e=pthread_rwlock_destroy(&r->native);
    if (!e) {
        Rwlock **link=&registry;
        while (*link!=r) link=&(*link)->next;
        *link=r->next; free(r); *handle=(Rwlock *)(uintptr_t)1;
    }
    pthread_mutex_unlock(&registry_lock); return error(e);
}
static ABI int32_t rwattr_init(void **attr) {
    if (!attr) return error(EINVAL);
    int32_t *a=calloc(4,sizeof(*a));
    if (!a) return error(ENOMEM);
    *attr=a; return 0;
}
static ABI int32_t rwattr_destroy(void **attr) {
    if (!attr || !*attr) return error(EINVAL);
    free(*attr); *attr=NULL; return 0;
}
static int32_t rwattr_get(int32_t *const *attr,int field,int32_t *out) {
    if (!attr || !*attr || !out) return error(EINVAL);
    *out=(*attr)[field]; return 0;
}
static int32_t rwattr_set(int32_t *const *attr,int field,int32_t value) {
    if (!attr || !*attr) return error(EINVAL);
    (*attr)[field]=value; return 0;
}
static ABI int32_t rwattr_get_shared(int32_t *const *a,int32_t *v) { return rwattr_get(a,0,v); }
static ABI int32_t rwattr_get_type(int32_t *const *a,int32_t *v) { return rwattr_get(a,1,v); }
static ABI int32_t rwattr_set_shared(int32_t *const *a,int32_t v) { return v ? error(EINVAL) : rwattr_set(a,0,v); }
static ABI int32_t rwattr_set_type(int32_t *const *a,int32_t v) { return rwattr_set(a,1,v); }
/* POSIX names return positive errno values. */
static int32_t posix(int32_t r) { return r ? (int32_t)((uint32_t)r&0xffff) : 0; }
static ABI int32_t posix_init(Rwlock **l,void *const *a) { return posix(rw_init(l,a,NULL)); }
static ABI int32_t posix_destroy(Rwlock **l) { return posix(rw_destroy(l)); }
static ABI int32_t posix_read(Rwlock **l) { return posix(rw_read(l)); }
static ABI int32_t posix_write(Rwlock **l) { return posix(rw_write(l)); }
static ABI int32_t posix_tryread(Rwlock **l) { return posix(rw_tryread(l)); }
static ABI int32_t posix_trywrite(Rwlock **l) { return posix(rw_trywrite(l)); }
static ABI int32_t posix_unlock(Rwlock **l) { return posix(rw_unlock(l)); }
static ABI int32_t posix_timedread(Rwlock **l,const GuestTime *t) { return posix(acquire(l,TIMED_READ,t)); }
static ABI int32_t posix_timedwrite(Rwlock **l,const GuestTime *t) { return posix(acquire(l,TIMED_WRITE,t)); }
static ABI int32_t posix_reltimedread(Rwlock **l,uint32_t usec) { return posix(rw_timedread(l,usec)); }
static ABI int32_t posix_reltimedwrite(Rwlock **l,uint32_t usec) { return posix(rw_timedwrite(l,usec)); }
static ABI int32_t posix_setname(Rwlock **l,const char *name) { (void)l; (void)name; return 0; }
static ABI int32_t posix_attr_init(void **a) { return posix(rwattr_init(a)); }
static ABI int32_t posix_attr_destroy(void **a) { return posix(rwattr_destroy(a)); }
static ABI int32_t posix_attr_get_shared(int32_t *const *a,int32_t *v) { return posix(rwattr_get_shared(a,v)); }
static ABI int32_t posix_attr_get_type(int32_t *const *a,int32_t *v) { return posix(rwattr_get_type(a,v)); }
static ABI int32_t posix_attr_set_shared(int32_t *const *a,int32_t v) { return posix(rwattr_set_shared(a,v)); }
static ABI int32_t posix_attr_set_type(int32_t *const *a,int32_t v) { return posix(rwattr_set_type(a,v)); }
static const RuntimeExport exports[]={
    {"scePthreadRwlockattrInit",rwattr_init}, {"scePthreadRwlockattrDestroy",rwattr_destroy},
    {"scePthreadRwlockattrGetpshared",rwattr_get_shared}, {"scePthreadRwlockattrSetpshared",rwattr_set_shared},
    {"scePthreadRwlockattrGettype",rwattr_get_type}, {"scePthreadRwlockattrSettype",rwattr_set_type},
    {"pthread_rwlock_init",posix_init}, {"pthread_rwlock_destroy",posix_destroy},
    {"pthread_rwlock_rdlock",posix_read}, {"pthread_rwlock_wrlock",posix_write},
    {"pthread_rwlock_tryrdlock",posix_tryread}, {"pthread_rwlock_trywrlock",posix_trywrite},
    {"pthread_rwlock_unlock",posix_unlock},
    {"pthread_rwlock_timedrdlock",posix_timedread}, {"pthread_rwlock_timedwrlock",posix_timedwrite},
    {"pthread_rwlock_reltimedrdlock_np",posix_reltimedread}, {"pthread_rwlock_reltimedwrlock_np",posix_reltimedwrite},
    {"pthread_rwlock_setname_np",posix_setname},
    {"pthread_rwlockattr_init",posix_attr_init}, {"pthread_rwlockattr_destroy",posix_attr_destroy},
    {"pthread_rwlockattr_getpshared",posix_attr_get_shared}, {"pthread_rwlockattr_setpshared",posix_attr_set_shared},
    {"pthread_rwlockattr_gettype_np",posix_attr_get_type}, {"pthread_rwlockattr_settype_np",posix_attr_set_type},
};
uintptr_t runtime_rwlock_resolve(const char *name) {
    if (!strcmp(name,"6ULAa0fq4jA#libkernel")) return (uintptr_t)rw_init;
    if (!strcmp(name,"BB+kb08Tl9A#libkernel")) return (uintptr_t)rw_destroy;
    if (!strcmp(name,"Ox9i0c7L5w0#libkernel")) return (uintptr_t)rw_read;
    if (!strcmp(name,"mqdNorrB+gI#libkernel")) return (uintptr_t)rw_write;
    if (!strcmp(name,"XD3mDeybCnk#libkernel")) return (uintptr_t)rw_tryread;
    if (!strcmp(name,"bIHoZCTomsI#libkernel")) return (uintptr_t)rw_trywrite;
    if (!strcmp(name,"+L98PIbGttk#libkernel")) return (uintptr_t)rw_unlock;
    if (!strcmp(name,"iPtZRWICjrM#libkernel")) return (uintptr_t)rw_timedread;
    if (!strcmp(name,"adh--6nIqTk#libkernel")) return (uintptr_t)rw_timedwrite;
    return RUNTIME_LOOKUP(exports,name);
}
void runtime_rwlock_waiting(void) {
    pthread_mutex_lock(&registry_lock);
    printf("Status: read locks given back by another thread: %zu\n",elsewhere);
    for (const Rwlock *r=registry;r;r=r->next) {
        if (!r->inflight) continue;
        printf("Status: read/write lock %p, %u waiting:",(const void *)r,r->inflight);
        for (const Holder *h=r->holders;h;h=h->next) {
            char name[17]="?";
            pthread_getname_np(h->thread,name,sizeof(name));
            printf(" %s%s%s%s",name,h->writer ? " writes" : "",h->readers ? " reads" : "",h->pending ? " waits" : "");
        }
        printf("\n");
    }
    pthread_mutex_unlock(&registry_lock);
}
void runtime_rwlock_report(void) {
    pthread_mutex_lock(&registry_lock);
    printf("Runtime: rwlocks created=%zu, reads=%zu, writes=%zu, unlocks=%zu\n",created,reads,writes,unlocks);
    pthread_mutex_unlock(&registry_lock);
}

