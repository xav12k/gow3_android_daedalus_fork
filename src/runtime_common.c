/* SPDX-License-Identifier: GPL-2.0-or-later
 * PS4 system functions that many games use and God of War III never calls: event flags, POSIX
 * semaphores, barriers, asynchronous file reads, system queries, random numbers, time zones.
 * Contracts follow shadPS4 (GPL-2.0-or-later); the event flags started as those of the Shadow of
 * the Colossus port on this same runtime (runtime_sotc.c, GPL-2.0-or-later).
 *
 * Only functions with a real answer are here. One that could only say "0" is left out: a game run
 * with GOW3_MISSING_IMPORTS=continue gets 0 from those anyway, and the log names them. */
#define _GNU_SOURCE
#define _CRT_RAND_S
#include "runtime.h"
#include "guest_cpu.h"
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/random.h>
#endif

#define KERNEL(e) ((int32_t)(UINT32_C(0x80020000)|(uint32_t)(e)))
enum { E_PERM=1, E_NOENT=2, E_SRCH=3, E_NOMEM=12, E_ACCES=13, E_FAULT=14, E_BUSY=16, E_INVAL=22, E_AGAIN=35,
       E_TIMEDOUT=60, E_NAMETOOLONG=63, E_CANCELED=85 };

static int32_t kernel(int32_t e) { return e ? KERNEL(e) : 0; }
static int32_t posix(int32_t e) { if (e) { *runtime_errno()=e; return -1; } return 0; }
static struct timespec after(uint64_t usec) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME,&t);
    const uint64_t ns=(uint64_t)t.tv_nsec+(usec%1000000)*1000;
    t.tv_sec+=(time_t)(usec/1000000+ns/1000000000); t.tv_nsec=(long)(ns%1000000000);
    return t;
}
static uint64_t since(const struct timespec *start) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME,&t);
    const int64_t usec=(int64_t)(t.tv_sec-start->tv_sec)*1000000+(t.tv_nsec-start->tv_nsec)/1000;
    return usec>0 ? (uint64_t)usec : 0;
}

/* ---- event flags ---- */
enum { EVF_AND=1, EVF_OR=2, EVF_CLEAR_ALL=0x10, EVF_CLEAR_PAT=0x20, EVF_MULTI=0x20 };
typedef struct EventWaiter {
    pthread_cond_t event;
    uint64_t bits, result;
    int mode, done;
    int32_t error;
    struct EventWaiter *next;
} EventWaiter;
typedef struct {
    pthread_mutex_t lock;
    uint64_t bits;
    int multi, deleted, reports;
    EventWaiter *waiters;
    char name[32];
} EventFlag;
static int evf_met(const EventFlag *f, uint64_t bits, int mode) {
    return (mode&0xf)==EVF_AND ? (f->bits&bits)==bits : (f->bits&bits)!=0;
}
static void evf_take(EventFlag *f, uint64_t bits, int mode) {
    if (mode&EVF_CLEAR_ALL) f->bits=0;
    else if (mode&EVF_CLEAR_PAT) f->bits&=~bits;
}
static void evf_finish(EventWaiter *w, uint64_t result, int32_t error) {
    w->result=result; w->error=error; w->done=1;
    pthread_cond_signal(&w->event);
}
static ABI int32_t evf_create(EventFlag **out, const char *name, uint32_t attr, uint64_t pattern, const void *option) {
    (void)option;
    if (!out || !name || (attr&~0x33u)) return KERNEL(E_INVAL);
    if (strlen(name)>=32) return KERNEL(E_NAMETOOLONG);
    EventFlag *f=calloc(1,sizeof(*f));
    if (!f) return KERNEL(E_NOMEM);
    pthread_mutex_init(&f->lock,NULL);
    f->bits=pattern; f->multi=(attr&EVF_MULTI)!=0;
    strcpy(f->name,name);
    *out=f;
    return 0;
}
/* The memory stays: another thread may still hold the handle and must find "deleted" there. */
static ABI int32_t evf_delete(EventFlag *f) {
    if (!f) return KERNEL(E_SRCH);
    pthread_mutex_lock(&f->lock);
    const int gone=f->deleted;
    f->deleted=1;
    for (EventWaiter *w=f->waiters;w;w=w->next) if (!w->done) evf_finish(w,f->bits,E_ACCES);
    pthread_mutex_unlock(&f->lock);
    return gone ? KERNEL(E_SRCH) : 0;
}
static ABI int32_t evf_set(EventFlag *f, uint64_t bits) {
    if (!f) return KERNEL(E_SRCH);
    pthread_mutex_lock(&f->lock);
    const int32_t e=f->deleted ? E_SRCH : 0;
    if (!e) {
        f->bits|=bits;
        for (EventWaiter *w=f->waiters;w;w=w->next) {
            if (w->done || !evf_met(f,w->bits,w->mode)) continue;
            const uint64_t seen=f->bits;
            evf_take(f,w->bits,w->mode);
            evf_finish(w,seen,0);
        }
    }
    pthread_mutex_unlock(&f->lock);
    return kernel(e);
}
/* Keeps only the bits of the pattern. */
static ABI int32_t evf_clear(EventFlag *f, uint64_t pattern) {
    if (!f) return KERNEL(E_SRCH);
    pthread_mutex_lock(&f->lock);
    const int32_t e=f->deleted ? E_SRCH : 0;
    if (!e) f->bits&=pattern;
    pthread_mutex_unlock(&f->lock);
    return kernel(e);
}
static ABI int32_t evf_cancel(EventFlag *f, uint64_t pattern, int32_t *waiting) {
    if (!f) return KERNEL(E_SRCH);
    pthread_mutex_lock(&f->lock);
    const int32_t e=f->deleted ? E_SRCH : 0;
    if (!e) {
        int32_t n=0;
        f->bits=pattern;
        for (EventWaiter *w=f->waiters;w;w=w->next) if (!w->done) { evf_finish(w,pattern,E_CANCELED); ++n; }
        if (waiting) *waiting=n;
    }
    pthread_mutex_unlock(&f->lock);
    return kernel(e);
}
static int32_t evf_wait_for(EventFlag *f, uint64_t bits, int mode, uint64_t *result, uint32_t *timeout, int poll) {
    if (!f) return E_SRCH;
    const int wait=mode&0xf, clear=mode&0xf0;
    if (!bits || (wait!=EVF_AND && wait!=EVF_OR) || (clear && clear!=EVF_CLEAR_ALL && clear!=EVF_CLEAR_PAT)) return E_INVAL;
    const struct timespec start=after(0), end=after(timeout ? *timeout : 0);
    pthread_mutex_lock(&f->lock);
    int32_t e=0;
    if (f->deleted) e=E_SRCH;
    else if (evf_met(f,bits,mode)) {
        if (result) *result=f->bits;
        evf_take(f,bits,mode);
    }
    else if (poll) { if (result) *result=f->bits; e=E_BUSY; }
    else if (!f->multi && f->waiters) e=E_PERM;
    else {
        EventWaiter w={.bits=bits,.mode=mode};
        pthread_cond_init(&w.event,NULL);
        EventWaiter **tail=&f->waiters;
        while (*tail) tail=&(*tail)->next;
        *tail=&w;
        while (!w.done) {
            /* A wait without a limit wakes after 10 s to say so in the log: a game that hangs at
             * start names what it is waiting for. Idle worker threads get there too, so each flag
             * says it twice at most. */
            const struct timespec slice=after(10000000);
            const int limited=timeout || f->reports<2;
            const int host=limited ? pthread_cond_timedwait(&w.event,&f->lock,timeout ? &end : &slice)
                                   : pthread_cond_wait(&w.event,&f->lock);
            if (w.done || host!=ETIMEDOUT) continue;
            if (timeout) { w.result=f->bits; w.error=E_TIMEDOUT; break; }
            ++f->reports;
            printf("Runtime: still waiting for event flag '%s' (bits 0x%" PRIx64 " of 0x%" PRIx64 ")\n",f->name,bits,f->bits);
        }
        for (EventWaiter **p=&f->waiters;*p;p=&(*p)->next) if (*p==&w) { *p=w.next; break; }
        pthread_cond_destroy(&w.event);
        if (result) *result=w.result;
        e=w.error;
    }
    pthread_mutex_unlock(&f->lock);
    if (timeout) {
        const uint64_t used=since(&start);
        *timeout=e==E_TIMEDOUT || used>=*timeout ? 0 : (uint32_t)(*timeout-used);
    }
    return e;
}
static ABI int32_t evf_wait(EventFlag *f, uint64_t bits, uint32_t mode, uint64_t *result, uint32_t *timeout) {
    return kernel(evf_wait_for(f,bits,(int)mode,result,timeout,0));
}
static ABI int32_t evf_poll(EventFlag *f, uint64_t bits, uint32_t mode, uint64_t *result) {
    return kernel(evf_wait_for(f,bits,(int)mode,result,NULL,1));
}

/* ---- POSIX and scePthread semaphores: the guest's sem_t holds a pointer to this ---- */
typedef struct { pthread_mutex_t lock; pthread_cond_t event; uint32_t value; char name[32]; } Semaphore;
typedef struct { int64_t sec, nsec; } GuestTimespec;
#define SEM_LIMIT 0x7fffffffu
static int32_t sem_create(Semaphore **out, uint32_t value) {
    if (!out || value>SEM_LIMIT) return E_INVAL;
    Semaphore *s=calloc(1,sizeof(*s));
    if (!s) return E_NOMEM;
    pthread_mutex_init(&s->lock,NULL); pthread_cond_init(&s->event,NULL);
    s->value=value; *out=s;
    return 0;
}
static int32_t sem_remove(Semaphore **slot) {
    if (!slot || !*slot) return E_INVAL;
    Semaphore *s=*slot;
    *slot=NULL;
    pthread_cond_destroy(&s->event); pthread_mutex_destroy(&s->lock);
    free(s);
    return 0;
}
enum { SEM_WAIT, SEM_TRY, SEM_UNTIL };
static int32_t sem_take(Semaphore **slot, int how, const struct timespec *end) {
    Semaphore *s=slot ? *slot : NULL;
    if (!s) return E_INVAL;
    int32_t e=0;
    pthread_mutex_lock(&s->lock);
    while (!s->value && !e) {
        if (how==SEM_TRY) e=E_AGAIN;
        else if (how==SEM_WAIT) pthread_cond_wait(&s->event,&s->lock);
        else if (!end || end->tv_nsec<0 || end->tv_nsec>=1000000000) e=E_INVAL;
        else if (pthread_cond_timedwait(&s->event,&s->lock,end)==ETIMEDOUT && !s->value) e=E_TIMEDOUT;
    }
    if (!e) --s->value;
    pthread_mutex_unlock(&s->lock);
    return e;
}
static int32_t sem_give(Semaphore **slot) {
    Semaphore *s=slot ? *slot : NULL;
    if (!s) return E_INVAL;
    int32_t e=0;
    pthread_mutex_lock(&s->lock);
    if (s->value==SEM_LIMIT) e=84; /* EOVERFLOW */
    else { ++s->value; pthread_cond_signal(&s->event); }
    pthread_mutex_unlock(&s->lock);
    return e;
}
static int32_t sem_read(Semaphore **slot, int32_t *value) {
    Semaphore *s=slot ? *slot : NULL;
    if (!s || !value) return E_INVAL;
    pthread_mutex_lock(&s->lock);
    *value=(int32_t)s->value;
    pthread_mutex_unlock(&s->lock);
    return 0;
}
static int32_t sem_take_within(Semaphore **s, uint32_t usec) { const struct timespec end=after(usec); return sem_take(s,SEM_UNTIL,&end); }
static ABI int32_t posix_sem_init(Semaphore **s, int32_t shared, uint32_t value) { (void)shared; return posix(sem_create(s,value)); }
static ABI int32_t posix_sem_destroy(Semaphore **s) { return posix(sem_remove(s)); }
static ABI int32_t posix_sem_wait(Semaphore **s) { return posix(sem_take(s,SEM_WAIT,NULL)); }
static ABI int32_t posix_sem_trywait(Semaphore **s) { return posix(sem_take(s,SEM_TRY,NULL)); }
static ABI int32_t posix_sem_timedwait(Semaphore **s, const GuestTimespec *t) {
    struct timespec end={0};
    if (t) { end.tv_sec=(time_t)t->sec; end.tv_nsec=(long)t->nsec; }
    return posix(sem_take(s,SEM_UNTIL,t ? &end : NULL));
}
static ABI int32_t posix_sem_reltimedwait(Semaphore **s, uint32_t usec) { return posix(sem_take_within(s,usec)); }
static ABI int32_t posix_sem_post(Semaphore **s) { return posix(sem_give(s)); }
static ABI int32_t posix_sem_getvalue(Semaphore **s, int32_t *value) { return posix(sem_read(s,value)); }
static ABI int32_t sce_sem_init(Semaphore **s, int32_t flag, uint32_t value, const char *name) { (void)name; return kernel(flag ? E_INVAL : sem_create(s,value)); }
static ABI int32_t sce_sem_destroy(Semaphore **s) { return kernel(sem_remove(s)); }
static ABI int32_t sce_sem_wait(Semaphore **s) { return kernel(sem_take(s,SEM_WAIT,NULL)); }
static ABI int32_t sce_sem_trywait(Semaphore **s) { return kernel(sem_take(s,SEM_TRY,NULL)); }
static ABI int32_t sce_sem_timedwait(Semaphore **s, uint32_t usec) { return kernel(sem_take_within(s,usec)); }
static ABI int32_t sce_sem_post(Semaphore **s) { return kernel(sem_give(s)); }
static ABI int32_t sce_sem_getvalue(Semaphore **s, int32_t *value) { return kernel(sem_read(s,value)); }

/* ---- barriers ---- */
typedef struct { pthread_mutex_t lock; pthread_cond_t event; uint32_t count, arrived; uint64_t round; } Barrier;
static int32_t barrier_create(Barrier **out, uint32_t count) {
    if (!out || !count) return E_INVAL;
    Barrier *b=calloc(1,sizeof(*b));
    if (!b) return E_NOMEM;
    pthread_mutex_init(&b->lock,NULL); pthread_cond_init(&b->event,NULL);
    b->count=count; *out=b;
    return 0;
}
/* -1 for one of the threads (PTHREAD_BARRIER_SERIAL_THREAD), 0 for the others. */
static int32_t barrier_pass(Barrier **slot) {
    Barrier *b=slot ? *slot : NULL;
    if (!b) return E_INVAL;
    int32_t result=0;
    pthread_mutex_lock(&b->lock);
    const uint64_t round=b->round;
    if (++b->arrived==b->count) { b->arrived=0; ++b->round; pthread_cond_broadcast(&b->event); result=-1; }
    else while (b->round==round) pthread_cond_wait(&b->event,&b->lock);
    pthread_mutex_unlock(&b->lock);
    return result;
}
/* Freed never: a thread the last round released may still be on its way out of the lock. */
static int32_t barrier_remove(Barrier **slot) {
    Barrier *b=slot ? *slot : NULL;
    if (!b) return E_INVAL;
    pthread_mutex_lock(&b->lock);
    const int busy=b->arrived!=0;
    pthread_mutex_unlock(&b->lock);
    if (busy) return E_BUSY;
    *slot=NULL;
    return 0;
}
static ABI int32_t posix_barrier_init(Barrier **b, const void *attr, uint32_t count) { (void)attr; return barrier_create(b,count); }
static ABI int32_t posix_barrier_wait(Barrier **b) { return barrier_pass(b); }
static ABI int32_t posix_barrier_destroy(Barrier **b) { return barrier_remove(b); }
static ABI int32_t sce_barrier_init(Barrier **b, const void *attr, uint32_t count, const char *name) { (void)attr; (void)name; return kernel(barrier_create(b,count)); }
static ABI int32_t sce_barrier_wait(Barrier **b) { const int32_t r=barrier_pass(b); return r>0 ? KERNEL(r) : r; }
static ABI int32_t sce_barrier_destroy(Barrier **b) { return kernel(barrier_remove(b)); }

/* ---- asynchronous file requests, done before the submit call returns ---- */
enum { AIO_COMPLETED=3, AIO_ABORTED=4, AIO_SLOTS=512 };
typedef struct { int64_t value; uint32_t state; } AioResult;
typedef struct { int64_t offset, size; void *buffer; AioResult *result; int32_t fd; } AioRequest;
_Static_assert(sizeof(AioResult)==16 && sizeof(AioRequest)==40,"SceKernelAioRWRequest layout");
static int32_t aio_states[AIO_SLOTS]; /* 0: never used */
static uint32_t aio_next=1;
static pthread_mutex_t aio_lock=PTHREAD_MUTEX_INITIALIZER;
static int32_t aio_slot(int32_t state) {
    pthread_mutex_lock(&aio_lock);
    const int32_t id=(int32_t)aio_next;
    aio_states[id]=state;
    if (++aio_next==AIO_SLOTS) aio_next=1; /* 0 is not an id */
    pthread_mutex_unlock(&aio_lock);
    return id;
}
static int32_t aio_run(const AioRequest *r, int write) {
    const int64_t n=r->size<0 ? -EINVAL : write ? runtime_file_pwrite(r->fd,r->buffer,(uint64_t)r->size,r->offset)
                                                 : runtime_file_pread(r->fd,r->buffer,(uint64_t)r->size,r->offset);
    const int32_t state=n<0 ? AIO_ABORTED : AIO_COMPLETED;
    if (r->result) *r->result=(AioResult){n<0 ? KERNEL(runtime_guest_errno((int)-n)) : n,(uint32_t)state};
    return state;
}
static int32_t aio_submit(const AioRequest *requests, int32_t count, int32_t *ids, int write, int multiple) {
    if (!requests || !ids) return KERNEL(E_FAULT);
    if (count<1 || count>128) return KERNEL(E_INVAL);
    for (int32_t i=0;i<count;++i) {
        const int32_t state=aio_run(&requests[i],write);
        if (multiple) ids[i]=aio_slot(state);
    }
    if (!multiple) ids[0]=aio_slot(AIO_COMPLETED);
    return 0;
}
static ABI int32_t aio_read(const AioRequest *r, int32_t n, int32_t priority, int32_t *id) { (void)priority; return aio_submit(r,n,id,0,0); }
static ABI int32_t aio_read_multiple(const AioRequest *r, int32_t n, int32_t priority, int32_t *ids) { (void)priority; return aio_submit(r,n,ids,0,1); }
static ABI int32_t aio_write(const AioRequest *r, int32_t n, int32_t priority, int32_t *id) { (void)priority; return aio_submit(r,n,id,1,0); }
static ABI int32_t aio_write_multiple(const AioRequest *r, int32_t n, int32_t priority, int32_t *ids) { (void)priority; return aio_submit(r,n,ids,1,1); }
static int32_t aio_state(const int32_t *ids, int32_t count, int32_t *states) {
    if (!ids || !states) return KERNEL(E_FAULT);
    if (count<1 || count>128) return KERNEL(E_INVAL);
    pthread_mutex_lock(&aio_lock);
    int32_t e=0;
    for (int32_t i=0;i<count;++i) if (ids[i]<=0 || ids[i]>=AIO_SLOTS || !aio_states[ids[i]]) e=E_SRCH;
    for (int32_t i=0;i<count && !e;++i) states[i]=aio_states[ids[i]];
    pthread_mutex_unlock(&aio_lock);
    return kernel(e);
}
static ABI int32_t aio_poll(int32_t id, int32_t *state) { return aio_state(&id,1,state); }
static ABI int32_t aio_poll_all(const int32_t *ids, int32_t n, int32_t *states) { return aio_state(ids,n,states); }
static ABI int32_t aio_wait(int32_t id, int32_t *state, uint32_t *usec) { (void)usec; return aio_state(&id,1,state); }
static ABI int32_t aio_wait_all(const int32_t *ids, int32_t n, int32_t *states, uint32_t mode, uint32_t *usec) {
    (void)usec;
    return mode!=1 && mode!=2 ? KERNEL(E_INVAL) : aio_state(ids,n,states);
}
static int32_t aio_forget(const int32_t *ids, int32_t count, int32_t *results) {
    if (!ids || !results) return KERNEL(E_FAULT);
    if (count<1 || count>128) return KERNEL(E_INVAL);
    pthread_mutex_lock(&aio_lock);
    for (int32_t i=0;i<count;++i) {
        const int known=ids[i]>0 && ids[i]<AIO_SLOTS && aio_states[ids[i]];
        results[i]=known ? 0 : KERNEL(E_SRCH);
        if (known) aio_states[ids[i]]=0;
    }
    pthread_mutex_unlock(&aio_lock);
    return 0;
}
static ABI int32_t aio_delete(int32_t id, int32_t *result) { return aio_forget(&id,1,result); }
static ABI int32_t aio_delete_all(const int32_t *ids, int32_t n, int32_t *results) { return aio_forget(ids,n,results); }

/* ---- the console ---- */
static uint32_t title_attributes; /* ATTRIBUTE of param.sfo */
void runtime_common_configure(uint32_t attributes) { title_attributes=attributes; }
static ABI int32_t is_base_ps4(void) { return 0; } /* not a PS4 Pro */
static ABI int32_t is_retail(void) { return 1; }
static ABI int32_t cpu_mode(void) {
    const int six=(title_attributes>>15)&1, seven=(title_attributes>>16)&1;
    return six && seven ? 2 : seven ? 5 : 0;
}
static ABI int32_t compiled_sdk(int32_t *version) {
    if (!version) return KERNEL(E_FAULT);
    const unsigned char *param=runtime_procparam();
    *version=0;
    if (param) memcpy(version,param+16,4);
    return *version ? 0 : KERNEL(E_INVAL);
}
#define SYSTEM_SOFTWARE UINT32_C(0x14050001)
typedef struct { uint64_t size; char text[28]; uint32_t number; } SoftwareVersion;
static ABI int32_t system_software(SoftwareVersion *out) {
    if (!out) return KERNEL(E_FAULT);
    out->number=SYSTEM_SOFTWARE;
    snprintf(out->text,sizeof(out->text),"%2x.%03x.%03x",SYSTEM_SOFTWARE>>24,(SYSTEM_SOFTWARE>>12)&0xfff,SYSTEM_SOFTWARE&0xfff);
    return 0;
}
static ABI uint32_t main_soc(void) { return 0x710f10; }
static ABI uint64_t cpu_frequency(void) { return guest_cpu_tsc_frequency(); }
static ABI const char *sandbox_word(void) { return "sys"; }
static ABI int32_t kernel_error(int32_t e) { return kernel(e); }
static ABI int32_t open_ps_id(unsigned char *id) {
    if (!id) return KERNEL(E_FAULT);
    memset(id,0,16); id[15]=1;
    return 0;
}
static ABI int32_t is_stack(const void *address, void **start, void **end) {
    (void)address;
    if (start) *start=NULL;
    if (end) *end=NULL;
    return 0;
}

/* ---- modules the game loads while it runs. Those it needs from the start are linked already. ---- */
static ABI int32_t load_module(const char *path, uint64_t size, const void *args, uint32_t flags, const void *option, int32_t *result) {
    (void)size; (void)args; (void)flags; (void)option; (void)result;
    printf("MISSING MODULE: the game wants to load %s while running (not supported yet)\n",path ? path : "(null)");
    return KERNEL(E_NOENT);
}
static ABI int32_t find_symbol(int32_t module, const char *symbol, void **address) {
    printf("MISSING SYMBOL: %s in module %d\n",symbol ? symbol : "(null)",module);
    if (address) *address=NULL;
    return KERNEL(E_SRCH);
}
static ABI int32_t module_list(int32_t *modules, uint64_t capacity, uint64_t *count) {
    if (!modules || !count) return KERNEL(E_FAULT);
    if (!capacity) return KERNEL(E_NOMEM);
    modules[0]=0; *count=1; /* the program */
    return 0;
}
static ABI int32_t module_info(int32_t module, void *info) { (void)module; return KERNEL(info ? E_SRCH : E_FAULT); }
static ABI int32_t module_unwind(uint64_t address, int32_t flags, void *info) { (void)address; (void)flags; return KERNEL(info ? E_SRCH : E_FAULT); }
static ABI int32_t sysmodule_internal(uint32_t id, uint64_t size, const void *args, uint32_t flags, int32_t *result) {
    (void)size; (void)args; (void)flags;
    printf("Runtime: internal system module 0x%x loaded (host implementation)\n",id);
    if (result) *result=0;
    return 0;
}

/* ---- random numbers ---- */
static int fill_random(void *out, size_t size) {
#ifdef _WIN32
    for (size_t i=0;i<size;i+=4) {
        unsigned int r;
        if (rand_s(&r)) return -1;
        memcpy((unsigned char *)out+i,&r,size-i<4 ? size-i : 4);
    }
    return 0;
#else
    return getrandom(out,size,0)==(ssize_t)size ? 0 : -1;
#endif
}
static ABI int32_t random_number(void *out, uint64_t size) {
    if (size>64 || (size && !out)) return (int32_t)UINT32_C(0x817c0016);
    return size && fill_random(out,(size_t)size) ? (int32_t)UINT32_C(0x817c00ff) : 0;
}
static ABI int32_t uuid_create(unsigned char *uuid) {
    if (!uuid || fill_random(uuid,16)) return KERNEL(E_INVAL);
    uuid[7]=(unsigned char)((uuid[7]&0x0f)|0x40); /* version 4; the third field is little endian */
    uuid[8]=(unsigned char)((uuid[8]&0x3f)|0x80);
    return 0;
}

/* ---- time zone. "west" is what is added to UTC, daylight saving time apart. ---- */
typedef struct { int64_t time; uint32_t west_sec, dst_sec; } TimeSec;
typedef struct { int32_t minutes_west, dst; } TimeZone;
static void zone_at(int64_t seconds, int32_t *east, int32_t *dst) {
    const time_t t=(time_t)seconds;
#ifdef _WIN32
    struct tm local;
    *dst=!localtime_s(&local,&t) && local.tm_isdst>0 ? 3600 : 0;
    *east=(int32_t)compat_utc_offset(t)-*dst;
#else
    struct tm local={0};
    localtime_r(&t,&local);
    *dst=local.tm_isdst>0 ? 3600 : 0;
    *east=(int32_t)local.tm_gmtoff-*dst;
#endif
}
static ABI int32_t utc_to_local(int64_t utc, int64_t *local, TimeSec *zone, uint64_t *dst_sec) {
    int32_t east, dst;
    zone_at(utc,&east,&dst);
    if (local) *local=utc+east+dst;
    if (zone) *zone=(TimeSec){utc,(uint32_t)east,(uint32_t)dst};
    if (dst_sec) *dst_sec=(uint64_t)dst;
    return 0;
}
static ABI int32_t local_to_utc(int64_t local, int64_t unused, int64_t *utc, TimeZone *zone, int32_t *dst_sec) {
    (void)unused;
    if (!zone) return KERNEL(E_INVAL);
    int32_t east, dst;
    zone_at(local,&east,&dst);
    *zone=(TimeZone){-east/60,dst/60};
    if (utc) *utc=local-east-dst;
    if (dst_sec) *dst_sec=dst;
    return 0;
}

/* ---- AppContent: scratch space (/temp0) in the app's folder; no add-ons are installed ---- */
#define CONTENT_PARAMETER ((int32_t)UINT32_C(0x80d90002))
#define CONTENT_NOT_FOUND ((int32_t)UINT32_C(0x80d90005))
#define CONTENT_NOT_OWNED ((int32_t)UINT32_C(0x80d90007))
static void temp_wipe(void) {
    char path[600];
    if (runtime_file_translate("/temp0",path,sizeof(path))) return;
    runtime_remove_tree(path);
    mkdir(path,0755);
}
static ABI int32_t temp_mount2(uint32_t option, char *point) { /* option 1: empty it first */
    if (!point) return CONTENT_PARAMETER;
    if (option&1) temp_wipe();
    memset(point,0,16); memcpy(point,"/temp0",7);
    return 0;
}
static ABI int32_t temp_mount(char *point) { return temp_mount2(1,point); }
static ABI int32_t temp_format(const char *point) { if (!point) return CONTENT_PARAMETER; temp_wipe(); return 0; }
static ABI int32_t space_kb(const char *point, uint64_t *kb) { (void)point; if (!kb) return CONTENT_PARAMETER; *kb=1048576; return 0; }
static ABI int32_t addon_unknown(void) { return CONTENT_NOT_OWNED; }
static ABI int32_t addon_missing(void) { return CONTENT_NOT_FOUND; }
static ABI int32_t param_string(uint32_t id, char *out, uint64_t size) { (void)id; if (out && size) *out=0; return CONTENT_PARAMETER; }

/* Names are found through src/engine_names.inc: run tools/make_engine_names.py after adding one. */
static const RuntimeExport exports[]={
    {"sceKernelCreateEventFlag",evf_create}, {"sceKernelDeleteEventFlag",evf_delete},
    {"sceKernelSetEventFlag",evf_set}, {"sceKernelClearEventFlag",evf_clear},
    {"sceKernelCancelEventFlag",evf_cancel}, {"sceKernelWaitEventFlag",evf_wait},
    {"sceKernelPollEventFlag",evf_poll},
    {"sem_init",posix_sem_init}, {"sem_destroy",posix_sem_destroy}, {"sem_wait",posix_sem_wait},
    {"sem_trywait",posix_sem_trywait}, {"sem_timedwait",posix_sem_timedwait},
    {"sem_reltimedwait_np",posix_sem_reltimedwait}, {"sem_post",posix_sem_post},
    {"sem_getvalue",posix_sem_getvalue},
    {"scePthreadSemInit",sce_sem_init}, {"scePthreadSemDestroy",sce_sem_destroy},
    {"scePthreadSemWait",sce_sem_wait}, {"scePthreadSemTrywait",sce_sem_trywait},
    {"scePthreadSemTimedwait",sce_sem_timedwait}, {"scePthreadSemPost",sce_sem_post},
    {"scePthreadSemGetvalue",sce_sem_getvalue},
    {"pthread_barrier_init",posix_barrier_init}, {"pthread_barrier_wait",posix_barrier_wait},
    {"pthread_barrier_destroy",posix_barrier_destroy},
    {"scePthreadBarrierInit",sce_barrier_init}, {"scePthreadBarrierWait",sce_barrier_wait},
    {"scePthreadBarrierDestroy",sce_barrier_destroy},
    {"sceKernelAioSubmitReadCommands",aio_read}, {"sceKernelAioSubmitReadCommandsMultiple",aio_read_multiple},
    {"sceKernelAioSubmitWriteCommands",aio_write}, {"sceKernelAioSubmitWriteCommandsMultiple",aio_write_multiple},
    {"sceKernelAioPollRequest",aio_poll}, {"sceKernelAioPollRequests",aio_poll_all},
    {"sceKernelAioWaitRequest",aio_wait}, {"sceKernelAioWaitRequests",aio_wait_all},
    {"sceKernelAioCancelRequest",aio_poll}, {"sceKernelAioCancelRequests",aio_poll_all}, /* too late to cancel */
    {"sceKernelAioDeleteRequest",aio_delete}, {"sceKernelAioDeleteRequests",aio_delete_all},
    {"sceKernelIsProspero",is_base_ps4}, {"sceKernelIsNeoMode",is_base_ps4}, {"sceKernelHasNeoMode",is_base_ps4}, {"sceKernelIsCEX",is_retail},
    {"sceKernelGetCpumode",cpu_mode}, {"sceKernelGetCompiledSdkVersion",compiled_sdk},
    {"sceKernelGetSystemSwVersion",system_software}, {"sceKernelGetMainSocId",main_soc},
    {"sceKernelGetCpuFrequency",cpu_frequency}, {"sceKernelGetFsSandboxRandomWord",sandbox_word},
    {"sceKernelError",kernel_error}, {"sceKernelGetOpenPsId",open_ps_id}, {"sceKernelIsStack",is_stack},
    {"sceKernelLoadStartModule",load_module}, {"sceKernelDlsym",find_symbol},
    {"sceKernelGetModuleList",module_list}, {"sceKernelGetModuleInfo",module_info},
    {"sceKernelGetModuleList2",module_list}, {"sceKernelGetModuleInfo2",module_info}, {"sceKernelGetModuleInfoInternal",module_info},
    {"sceKernelGetModuleInfoForUnwind",module_unwind}, {"sceSysmoduleGetModuleInfoForUnwind",module_unwind},
    {"sceSysmoduleLoadModuleInternalWithArg",sysmodule_internal},
    {"sceRandomGetRandomNumber",random_number}, {"sceKernelUuidCreate",uuid_create},
    {"sceKernelConvertUtcToLocaltime",utc_to_local}, {"sceKernelConvertLocaltimeToUtc",local_to_utc},
    {"sceAppContentTemporaryDataMount",temp_mount}, {"sceAppContentTemporaryDataMount2",temp_mount2},
    {"sceAppContentTemporaryDataFormat",temp_format},
    {"sceAppContentTemporaryDataGetAvailableSpaceKb",space_kb}, {"sceAppContentDownloadDataGetAvailableSpaceKb",space_kb},
    {"sceAppContentGetAddcontInfo",addon_unknown}, {"sceAppContentGetEntitlementKey",addon_unknown},
    {"sceAppContentAddcontMount",addon_missing}, {"sceAppContentGetAddcontDownloadProgress",addon_missing},
    {"sceAppContentAppParamGetString",param_string},
};
uintptr_t runtime_common_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
