/* Guest threads on host pthreads. Each guest thread owns a FreeBSD-style TCB
 * (variant II: static TLS below the TCB). The loader rewrites the eboot's
 * `mov rax, fs:[0]` into `mov rax, gs:[0]`, so GS base = guest TCB while glibc
 * keeps FS. Priorities/affinity are recorded, not enforced by a PS4 scheduler.
 * Windows: GS is the TEB and cannot be moved. The guest TCB lives in a TLS slot of the TEB
 * instead, and the loader rewrites the load to `mov rax, gs:[0x1480+8*slot]` (TlsSlots),
 * the same 9-byte instruction with another displacement. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <errno.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/syscall.h>
#include <sys/mman.h>
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define ATTR_MAGIC UINT32_C(0x41545452)
#define STACK_MARGIN (256*1024)
#define MIN_STACK (64*1024)
#define DEFAULT_STACK (1024*1024)
#define DEFAULT_PRIO 700

typedef void *(ABI *GuestEntry)(void *);
typedef struct ThreadAttr {
    uint32_t magic;
    int detached, policy, prio, inherit, scope;
    uint64_t stack, guard, affinity;
    void *stack_address;
    struct ThreadAttr *next;
} ThreadAttr;
typedef struct GuestThread {
    /* Guest-visible TCB is allocated separately; this is the ScePthread handle. */
    uint64_t *tcb;
    unsigned char *tls_block;
    /* Separate guest stack when the guest CPU is not the host's (JIT): host calls into guest
     * code that is not nested in guest code (thread entries, HLE callbacks) run on it. */
    unsigned char *guest_stack;
    size_t guest_stack_size;
    pthread_t host;
    GuestEntry entry;
    void *argument, *result;
    ThreadAttr attr;
    char name[32];
    int detached, finished, joined, host_owned;
#ifdef _WIN32
    gow3_jmp_buf exit_jump; /* no SEH unwinding through guest frames */
#else
    jmp_buf exit_jump;
#endif
    struct GuestThread *next;
} GuestThread;

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static ThreadAttr *attributes;
static void *thread_object_alloc(size_t bytes) {
#ifdef __ANDROID__
    return runtime_low_map(bytes,PROT_READ|PROT_WRITE);
#else
    return calloc(1,bytes);
#endif
}
static void thread_attr_free(void *p) {
#ifdef __ANDROID__
    munmap(p,16384); // runtime_low_map rounds these small objects to the guest page size.
#else
    free(p);
#endif
}

static GuestThread *threads;
static _Thread_local GuestThread *current;
static _Thread_local int32_t guest_errno;
static const unsigned char *tls_template;
static uint64_t tls_filesz, tls_memsz, tls_align=16;
static size_t created, joined_count, exited;

void runtime_set_main_tls(const void *data,uint64_t filesz,uint64_t memsz,uint64_t align) {
    tls_template=data; tls_filesz=filesz; tls_memsz=memsz; tls_align=align ? align : 16;
}
static uint64_t tls_offset(void) { return (tls_memsz+tls_align-1)&~(tls_align-1); }
#ifdef _WIN32
/* TEB TlsSlots[64] start at gs:0x1480; slots 64+ live elsewhere and cannot be used. */
static DWORD tls_slot=TLS_OUT_OF_INDEXES;
uint32_t runtime_thread_tcb_offset(void) {
    if (tls_slot==TLS_OUT_OF_INDEXES) {
        tls_slot=TlsAlloc();
        if (tls_slot>=64) { fprintf(stderr,"STOP: no TEB TLS slot below 64 (got %lu)\n",tls_slot); exit(21); }
    }
    return 0x1480+8*(uint32_t)tls_slot;
}
static void set_gs(void *base) {
    runtime_thread_tcb_offset();
    if (!TlsSetValue(tls_slot,base)) { fprintf(stderr,"STOP: TlsSetValue failed (%lu)\n",GetLastError()); exit(21); }
}
#define tls_block_alloc(size) _aligned_malloc(size,64)
#else
/* The guest TCB base goes through the boundary: on x86-64 hosts it is arch_prctl(ARCH_SET_GS)
 * (src/runtime_cpu.c); with the JIT the guest CPU owns how the guest sees GS. */
static void set_gs(void *base) { guest_cpu_set_gs(base); }
#ifdef __ANDROID__
// Guest TCB/static TLS pointers must stay below 40 bits; Scudo addresses need not.
#define tls_block_alloc(size) runtime_low_map(size,PROT_READ|PROT_WRITE)
#else
#define tls_block_alloc(size) aligned_alloc(64,size)
#endif
#endif
/* Build TCB/static TLS for the calling host thread and point GS at it. */
static void attach(GuestThread *t) {
    uint64_t offset=tls_offset();
    size_t total=offset+256;
    unsigned char *block=tls_block_alloc((total+63)&~(size_t)63);
    if (!block) { fputs("Cannot allocate guest TLS\n",stderr); exit(1); }
    memset(block,0,total);
    if (tls_filesz) memcpy(block,tls_template,tls_filesz);
    uint64_t *tcb=(uint64_t *)(block+offset);
    static uint64_t dtv[3];
    tcb[0]=(uint64_t)(uintptr_t)tcb;         /* tcb_self */
    tcb[1]=(uint64_t)(uintptr_t)dtv;         /* tcb_dtv (static module only) */
    tcb[2]=(uint64_t)(uintptr_t)t;           /* tcb_thread */
    t->tls_block=block; t->tcb=tcb;
    set_gs(tcb);
    current=t;
}
static GuestThread *new_thread(void) {
    GuestThread *t=thread_object_alloc(sizeof(*t));
    if (!t) return NULL;
    t->attr=(ThreadAttr){.magic=ATTR_MAGIC,.policy=1,.prio=DEFAULT_PRIO,.stack=DEFAULT_STACK,.affinity=0x7f};
    return t;
}
static void publish(GuestThread *t) {
    pthread_mutex_lock(&lock); t->next=threads; threads=t; pthread_mutex_unlock(&lock);
}
/* Host threads that call into guest code without being created by the guest
 * (the main thread, test threads) get a record on first use. */
GuestThread *runtime_thread_current(void) {
    if (current) return current;
    GuestThread *t=new_thread();
    if (!t) { fputs("Cannot allocate guest thread\n",stderr); exit(1); }
    t->host=pthread_self(); t->host_owned=1;
    snprintf(t->name,sizeof(t->name),"host");
    attach(t); publish(t);
    return t;
}
/* Host threads that call guest code (HLE decoders invoking guest callbacks) need
 * a TCB/TLS like guest threads; the record lives until process exit. */
void runtime_thread_attach_host(const char *name) {
    GuestThread *t=runtime_thread_current();
    snprintf(t->name,sizeof(t->name),"%s",name ? name : "host");
}
void runtime_thread_attach_main(void) {
    GuestThread *t=runtime_thread_current();
    snprintf(t->name,sizeof(t->name),"main");
}
static GuestThread *find_thread(void *handle) {
    GuestThread *found=NULL;
    pthread_mutex_lock(&lock);
    for (GuestThread *t=threads;t;t=t->next) if (t==handle) { found=t; break; }
    pthread_mutex_unlock(&lock);
    return found;
}
static ThreadAttr *find_attr(ThreadAttr **slot) {
    if (!slot || !*slot) return NULL;
    ThreadAttr *found=NULL;
    pthread_mutex_lock(&lock);
    for (ThreadAttr *a=attributes;a;a=a->next) if (a==*slot && a->magic==ATTR_MAGIC) { found=a; break; }
    pthread_mutex_unlock(&lock);
    return found;
}

static ABI void *thread_self(void) { return runtime_thread_current(); }
static ABI int32_t *guest_error(void) { return &guest_errno; }
int32_t *runtime_errno(void) { return &guest_errno; }

static ABI int32_t attr_init(ThreadAttr **out) {
    if (!out) return ERR(22);
    ThreadAttr *a=thread_object_alloc(sizeof(*a));
    if (!a) return ERR(12);
    *a=(ThreadAttr){.magic=ATTR_MAGIC,.policy=1,.prio=DEFAULT_PRIO,.inherit=4,.stack=DEFAULT_STACK,.guard=4096,.affinity=0x7f};
    pthread_mutex_lock(&lock); a->next=attributes; attributes=a; pthread_mutex_unlock(&lock);
    *out=a; return 0;
}
static ABI int32_t attr_destroy(ThreadAttr **slot) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    pthread_mutex_lock(&lock);
    ThreadAttr **link=&attributes;
    while (*link!=a) link=&(*link)->next;
    *link=a->next; a->magic=0;
    pthread_mutex_unlock(&lock);
    thread_attr_free(a); *slot=NULL; return 0;
}
static ABI int32_t attr_get(void *thread,ThreadAttr **out) {
    ThreadAttr *a=find_attr(out);
    if (!a || !thread) return ERR(22);
    GuestThread *t=find_thread(thread);
    if (!t) return ERR(3);
    ThreadAttr *next=a->next;
    *a=t->attr; a->magic=ATTR_MAGIC; a->next=next;
    a->detached=t->detached;
    if (t->guest_stack) { a->stack_address=t->guest_stack; a->stack=t->guest_stack_size; }
    return 0;
}
static ABI int32_t attr_set_stack(ThreadAttr **slot,uint64_t size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || size<16384) return ERR(22);
    a->stack=size; return 0;
}
static ABI int32_t attr_get_stack(ThreadAttr **slot,uint64_t *size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !size) return ERR(22);
    *size=a->stack; return 0;
}
static ABI int32_t attr_set_detach(ThreadAttr **slot,int state) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (state!=0 && state!=1)) return ERR(22);
    a->detached=state; return 0;
}
static ABI int32_t attr_get_detach(ThreadAttr **slot,int *state) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !state) return ERR(22);
    *state=a->detached; return 0;
}
static ABI int32_t attr_set_policy(ThreadAttr **slot,int policy) {
    ThreadAttr *a=find_attr(slot);
    if (!a || policy<1 || policy>3) return ERR(22);
    a->policy=policy; return 0;
}
static ABI int32_t attr_set_inherit(ThreadAttr **slot,int inherit) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (inherit!=0 && inherit!=4)) return ERR(22);
    a->inherit=inherit; return 0;
}
static ABI int32_t attr_set_param(ThreadAttr **slot,const int *param) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !param) return ERR(22);
    a->prio=*param; return 0;
}
static ABI int32_t attr_get_param(ThreadAttr **slot,int *param) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !param) return ERR(22);
    *param=a->prio; return 0;
}
static ABI int32_t attr_set_affinity(ThreadAttr **slot,uint64_t mask) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    a->affinity=mask; return 0;
}
static ABI int32_t attr_affinity(ThreadAttr **slot,uint64_t *mask) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !mask) return ERR(22);
    *mask=a->affinity; return 0;
}
static ABI int32_t attr_set_guard(ThreadAttr **slot,uint64_t size) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    a->guard=size; return 0;
}
static ABI int32_t attr_get_guard(ThreadAttr **slot,uint64_t *size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !size) return ERR(22);
    *size=a->guard; return 0;
}
static ABI int32_t attr_get_policy(ThreadAttr **slot,int *policy) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !policy) return ERR(22);
    *policy=a->policy; return 0;
}
static ABI int32_t attr_get_inherit(ThreadAttr **slot,int *inherit) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !inherit) return ERR(22);
    *inherit=a->inherit; return 0;
}
static ABI int32_t attr_set_scope(ThreadAttr **slot,int scope) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (scope!=0 && scope!=2)) return ERR(22);
    a->scope=scope; return 0;
}
static ABI int32_t attr_get_scope(ThreadAttr **slot,int *scope) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !scope) return ERR(22);
    *scope=a->scope; return 0;
}
/* A stack the guest supplies is recorded only: every thread gets its own below 1 TiB. */
static ABI int32_t attr_set_stack_address(ThreadAttr **slot,void *address) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !address) return ERR(22);
    a->stack_address=address; return 0;
}
static ABI int32_t attr_get_stack_address(ThreadAttr **slot,void **address) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !address) return ERR(22);
    *address=a->stack_address; return 0;
}
static ABI int32_t attr_set_stack_range(ThreadAttr **slot,void *address,uint64_t size) {
    int32_t e=address ? attr_set_stack(slot,size) : ERR(22);
    return e ? e : attr_set_stack_address(slot,address);
}
static ABI int32_t attr_get_stack_range(ThreadAttr **slot,void **address,uint64_t *size) {
    int32_t e=address && size ? attr_get_stack(slot,size) : ERR(22);
    return e ? e : attr_get_stack_address(slot,address);
}

/* Linux thread names hold 15 characters; longer ones would be rejected. */
static void set_host_name(const char *name) {
    char host[16]={0};
    memcpy(host,name,strnlen(name,sizeof(host)-1));
    pthread_setname_np(pthread_self(),host);
}
#ifdef _WIN32
#define exit_setjmp(t) gow3_setjmp((t)->exit_jump)
#define exit_longjmp(t) gow3_longjmp((t)->exit_jump,1)
#else
#define exit_setjmp(t) setjmp((t)->exit_jump)
#define exit_longjmp(t) longjmp((t)->exit_jump,1)
#endif
static void *host_start(void *p) {
    GuestThread *t=p;
    attach(t);
    set_host_name(t->name);
    /* The guest entry runs through the boundary: with the JIT the host calls guest code, which
     * may not be nested in guest code, so it runs on this thread's guest stack. */
    if (t->guest_stack) guest_cpu_thread_stack(t->guest_stack+t->guest_stack_size,t->guest_stack_size);
    const uint64_t argument=(uint64_t)(uintptr_t)t->argument;
    if (!exit_setjmp(t)) t->result=(void *)(uintptr_t)guest_cpu_call((uintptr_t)t->entry,1,&argument);
    else guest_cpu_abandon();
    runtime_thread_keys_cleanup();
    guest_cpu_thread_end();
    pthread_mutex_lock(&lock); t->finished=1; ++exited; pthread_mutex_unlock(&lock);
    return t->result;
}
/* How often a thread of this name was created, this one included (for the log). */
static unsigned times_created(const char *name) {
    static struct { char name[32]; unsigned times; } seen[96];
    static pthread_mutex_t seen_lock=PTHREAD_MUTEX_INITIALIZER;
    unsigned times=1;
    pthread_mutex_lock(&seen_lock);
    for (size_t i=0;i<sizeof(seen)/sizeof(*seen);++i) {
        if (!seen[i].times) snprintf(seen[i].name,sizeof(seen[i].name),"%s",name);
        if (!strncmp(seen[i].name,name,sizeof(seen[i].name)-1)) { times=++seen[i].times; break; }
    }
    pthread_mutex_unlock(&seen_lock);
    return times;
}
static int32_t create(GuestThread **out,ThreadAttr **attr_slot,GuestEntry entry,void *argument,const char *name) {
    if (!out || !entry) return ERR(22);
    ThreadAttr *a=NULL;
    if (attr_slot && !(a=find_attr(attr_slot))) return ERR(22);
    GuestThread *t=new_thread();
    if (!t) return ERR(12);
    if (a) { t->attr=*a; t->attr.next=NULL; }
    t->entry=entry; t->argument=argument; t->detached=t->attr.detached;
    snprintf(t->name,sizeof(t->name),"%s",name ? name : "guest");
    pthread_attr_t host;
    pthread_attr_init(&host);
    uint64_t stack=t->attr.stack<MIN_STACK ? MIN_STACK : t->attr.stack;
    /* Stacks below 1 TiB as on PS4; guest code may pack stack addresses. */
    size_t stack_bytes=(size_t)stack+STACK_MARGIN;
#ifdef _WIN32
    /* Windows places the stack itself (low: no high-entropy ASLR) and commits all of it:
     * guest code has no stack probes and would step over the guard page. */
    pthread_attr_setstacksize(&host,stack_bytes);
#else
    void *stack_memory=runtime_low_map(stack_bytes,PROT_READ|PROT_WRITE);
    if (stack_memory) pthread_attr_setstack(&host,stack_memory,stack_bytes);
    else pthread_attr_setstacksize(&host,stack_bytes);
#endif
#ifndef GUEST_CPU_NATIVE
    /* With the JIT, guest frames run on their own stack (below 1 TiB), not the host pthread's. */
    t->guest_stack=runtime_low_map((size_t)stack,PROT_READ|PROT_WRITE);
    if (!t->guest_stack) { fputs("STOP: cannot allocate a guest thread stack\n",stderr); exit(21); }
    t->guest_stack_size=(size_t)stack;
#endif
    publish(t);
    /* Publish the handle before the thread can run and inspect itself. */
    *out=t;
    int e=pthread_create(&t->host,&host,host_start,t);
    pthread_attr_destroy(&host);
    if (e) { fprintf(stderr,"STOP: host pthread_create failed: %d\n",e); exit(21); }
    if (t->detached) pthread_detach(t->host);
    pthread_mutex_lock(&lock); ++created; pthread_mutex_unlock(&lock);
    const unsigned times=times_created(t->name);
    if (times<=4) printf("Runtime: guest thread '%s' created (stack=%llu, prio=%d)%s\n",t->name,(unsigned long long)stack,t->attr.prio,times==4 ? "; not listed again" : "");
    return 0;
}
static ABI int32_t thread_create(GuestThread **out,ThreadAttr **attr,GuestEntry entry,void *argument,const char *name) {
    return create(out,attr,entry,argument,name);
}
static ABI int32_t thread_join(GuestThread *t,void **result) {
    if (!find_thread(t) || t->host_owned) return ERR(3);
    if (t==current) return ERR(11);
    if (t->detached || t->joined) return ERR(22);
    t->joined=1;
    void *value=NULL;
    int e=pthread_join(t->host,&value);
    if (e) { fprintf(stderr,"STOP: host pthread_join failed: %d\n",e); exit(21); }
    if (result) *result=t->result;
    pthread_mutex_lock(&lock); ++joined_count; pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t thread_detach(GuestThread *t) {
    if (!find_thread(t)) return ERR(3);
    if (t->detached) return ERR(22);
    t->detached=1;
    if (!t->host_owned) pthread_detach(t->host);
    return 0;
}
static ABI __attribute__((noreturn)) void thread_exit(void *value) {
    GuestThread *t=runtime_thread_current();
    if (t->host_owned) {
        /* The main thread may end while the others go on; the process lives until they do. */
        printf("Runtime: the main thread '%s' ended; the others go on\n",t->name);
        fflush(stdout);
        for (;;) sleep(3600);
    }
    t->result=value;
    /* No host unwinder: guest frames have no registered FDEs. */
    exit_longjmp(t);
}
static ABI int32_t thread_yield(void) { runtime_idle_yield(); return 0; }
static ABI int32_t thread_get_prio(GuestThread *t,int *prio) {
    if (!find_thread(t)) return ERR(3);
    if (!prio) return ERR(22);
    *prio=t->attr.prio; return 0;
}
static ABI int32_t thread_set_prio(GuestThread *t,int prio) {
    if (!find_thread(t)) return ERR(3);
    t->attr.prio=prio; return 0;
}
static ABI int32_t thread_set_affinity(GuestThread *t,uint64_t mask) {
    if (!find_thread(t)) return ERR(3);
    t->attr.affinity=mask; return 0;
}
static ABI int32_t thread_get_affinity(GuestThread *t,uint64_t *mask) {
    if (!find_thread(t)) return ERR(3);
    if (!mask) return ERR(22);
    *mask=t->attr.affinity; return 0;
}
static ABI int32_t thread_rename(GuestThread *t,const char *name) {
    if (!find_thread(t)) return ERR(3);
    if (!name) return ERR(22);
    snprintf(t->name,sizeof(t->name),"%s",name);
    if (t==current) set_host_name(t->name);
    return 0;
}
static ABI int32_t thread_equal(GuestThread *a,GuestThread *b) { return a==b; }
static ABI int32_t thread_get_name(GuestThread *t,char *name) { /* 32 bytes */
    if (!find_thread(t)) return ERR(3);
    if (!name) return ERR(22);
    memcpy(name,t->name,sizeof(t->name)); return 0;
}
static ABI int32_t thread_get_schedule(GuestThread *t,int *policy,int *param) {
    if (!find_thread(t)) return ERR(3);
    if (!policy || !param) return ERR(22);
    *policy=t->attr.policy; *param=t->attr.prio; return 0;
}
static ABI int32_t thread_set_schedule(GuestThread *t,int policy,const int *param) {
    if (!find_thread(t)) return ERR(3);
    if (!param || policy<1 || policy>3) return ERR(22);
    t->attr.policy=policy; t->attr.prio=*param; return 0;
}
/* FIFO and round robin (1 and 3); 256 is the highest PS4 priority and 767 the lowest. */
static ABI int32_t schedule_highest(int policy) { return policy==1 || policy==3 ? 256 : 22; }
static ABI int32_t schedule_lowest(int policy) { return policy==1 || policy==3 ? 767 : 22; }
static ABI int32_t thread_id(void) {
#ifdef _WIN32
    return (int32_t)GetCurrentThreadId();
#else
    return (int32_t)syscall(SYS_gettid);
#endif
}
/* Threads are never cancelled: the state (0, 1) and type (0, 2) are what the guest set. */
static _Thread_local int cancel_state, cancel_type;
static int32_t cancel_set(int *slot,int value,int other,int *old) {
    if (value!=0 && value!=other) return ERR(22);
    if (old) *old=*slot;
    *slot=value; return 0;
}
static ABI int32_t thread_cancel_state(int state,int *old) { return cancel_set(&cancel_state,state,1,old); }
static ABI int32_t thread_cancel_type(int type,int *old) { return cancel_set(&cancel_type,type,2,old); }
static ABI void thread_test_cancel(void) {}
/* Static TLS of the calling thread, as __tls_get_addr(module 1, offset) finds it. */
void *runtime_thread_static_tls(uint64_t offset) {
    GuestThread *t=runtime_thread_current();
    return offset<tls_memsz ? t->tls_block+offset : NULL;
}

/* POSIX (libScePosix) variants return positive errno values. */
static int32_t posix(int32_t r) { return r ? (int32_t)((uint32_t)r&0xffff) : 0; }
static ABI int32_t posix_attr_init(ThreadAttr **a) { return posix(attr_init(a)); }
static ABI int32_t posix_attr_destroy(ThreadAttr **a) { return posix(attr_destroy(a)); }
static ABI int32_t posix_attr_set_detach(ThreadAttr **a,int s) { return posix(attr_set_detach(a,s)); }
static ABI int32_t posix_attr_set_stack(ThreadAttr **a,uint64_t s) { return posix(attr_set_stack(a,s)); }
static ABI int32_t posix_attr_set_param(ThreadAttr **a,const int *p) { return posix(attr_set_param(a,p)); }
static ABI int32_t posix_create(GuestThread **t,ThreadAttr **a,GuestEntry e,void *arg) { return posix(create(t,a,e,arg,"posix")); }
static ABI int32_t posix_create_name(GuestThread **t,ThreadAttr **a,GuestEntry e,void *arg,const char *name) { return posix(create(t,a,e,arg,name)); }
static ABI int32_t posix_join(GuestThread *t,void **r) { return posix(thread_join(t,r)); }
static ABI int32_t posix_timedjoin(GuestThread *t,void **r,const void *until) { (void)until; return posix(thread_join(t,r)); }
static ABI int32_t posix_attr_get(void *t,ThreadAttr **a) { return posix(attr_get(t,a)); }
static ABI int32_t posix_attr_get_detach(ThreadAttr **a,int *v) { return posix(attr_get_detach(a,v)); }
static ABI int32_t posix_attr_get_guard(ThreadAttr **a,uint64_t *v) { return posix(attr_get_guard(a,v)); }
static ABI int32_t posix_attr_set_guard(ThreadAttr **a,uint64_t v) { return posix(attr_set_guard(a,v)); }
static ABI int32_t posix_attr_get_inherit(ThreadAttr **a,int *v) { return posix(attr_get_inherit(a,v)); }
static ABI int32_t posix_attr_set_inherit(ThreadAttr **a,int v) { return posix(attr_set_inherit(a,v)); }
static ABI int32_t posix_attr_get_param(ThreadAttr **a,int *v) { return posix(attr_get_param(a,v)); }
static ABI int32_t posix_attr_get_policy(ThreadAttr **a,int *v) { return posix(attr_get_policy(a,v)); }
static ABI int32_t posix_attr_set_policy(ThreadAttr **a,int v) { return posix(attr_set_policy(a,v)); }
static ABI int32_t posix_attr_get_scope(ThreadAttr **a,int *v) { return posix(attr_get_scope(a,v)); }
static ABI int32_t posix_attr_set_scope(ThreadAttr **a,int v) { return posix(attr_set_scope(a,v)); }
static ABI int32_t posix_attr_get_stack(ThreadAttr **a,uint64_t *v) { return posix(attr_get_stack(a,v)); }
static ABI int32_t posix_attr_get_stack_range(ThreadAttr **a,void **p,uint64_t *v) { return posix(attr_get_stack_range(a,p,v)); }
static ABI int32_t posix_attr_set_stack_range(ThreadAttr **a,void *p,uint64_t v) { return posix(attr_set_stack_range(a,p,v)); }
static ABI int32_t posix_attr_get_stack_address(ThreadAttr **a,void **p) { return posix(attr_get_stack_address(a,p)); }
static ABI int32_t posix_attr_set_stack_address(ThreadAttr **a,void *p) { return posix(attr_set_stack_address(a,p)); }
/* The cpuset variants: a mask of any size, of which a PS4 has the low 7 or 8 bits. */
static ABI int32_t posix_attr_get_affinity(ThreadAttr **a,uint64_t size,uint64_t *mask) {
    if (size<8) return 34; /* ERANGE */
    if (mask) memset(mask,0,size);
    return posix(attr_affinity(a,mask));
}
static ABI int32_t posix_attr_set_affinity(ThreadAttr **a,uint64_t size,const uint64_t *mask) {
    return size<8 || !mask ? 22 : posix(attr_set_affinity(a,*mask));
}
static ABI int32_t posix_get_affinity(GuestThread *t,uint64_t size,uint64_t *mask) {
    if (size<8) return 34;
    if (mask) memset(mask,0,size);
    return posix(thread_get_affinity(t,mask));
}
static ABI int32_t posix_set_affinity(GuestThread *t,uint64_t size,const uint64_t *mask) {
    return size<8 || !mask ? 22 : posix(thread_set_affinity(t,*mask));
}
static ABI int32_t posix_detach(GuestThread *t) { return posix(thread_detach(t)); }
static ABI int32_t posix_set_prio(GuestThread *t,int v) { return posix(thread_set_prio(t,v)); }
static ABI int32_t posix_get_schedule(GuestThread *t,int *policy,int *param) { return posix(thread_get_schedule(t,policy,param)); }
static ABI int32_t posix_set_schedule(GuestThread *t,int policy,const int *param) { return posix(thread_set_schedule(t,policy,param)); }
static ABI int32_t posix_rename(GuestThread *t,const char *name) { return posix(thread_rename(t,name)); }
static ABI void posix_set_name(GuestThread *t,const char *name) { thread_rename(t,name); }
static ABI int32_t posix_get_name(GuestThread *t,char *name) { return posix(thread_get_name(t,name)); }
static ABI int32_t posix_cancel_state(int v,int *old) { return posix(thread_cancel_state(v,old)); }
static ABI int32_t posix_cancel_type(int v,int *old) { return posix(thread_cancel_type(v,old)); }
static const RuntimeExport exports[]={
    {"scePthreadAttrGetguardsize",attr_get_guard}, {"scePthreadAttrGetschedpolicy",attr_get_policy},
    {"scePthreadAttrGetinheritsched",attr_get_inherit}, {"scePthreadAttrGetscope",attr_get_scope},
    {"scePthreadAttrSetscope",attr_set_scope}, {"scePthreadAttrGetstack",attr_get_stack_range},
    {"scePthreadAttrSetstack",attr_set_stack_range}, {"scePthreadAttrGetstackaddr",attr_get_stack_address},
    {"scePthreadAttrSetstackaddr",attr_set_stack_address},
    {"scePthreadGetname",thread_get_name}, {"scePthreadGetthreadid",thread_id},
    {"scePthreadGetschedparam",thread_get_schedule}, {"scePthreadSetschedparam",thread_set_schedule},
    {"scePthreadSetcancelstate",thread_cancel_state}, {"scePthreadSetcanceltype",thread_cancel_type},
    {"scePthreadTestcancel",thread_test_cancel},
    {"sched_get_priority_max",schedule_highest}, {"sched_get_priority_min",schedule_lowest},
    {"pthread_attr_get_np",posix_attr_get}, {"pthread_attr_getdetachstate",posix_attr_get_detach},
    {"pthread_attr_getguardsize",posix_attr_get_guard}, {"pthread_attr_setguardsize",posix_attr_set_guard},
    {"pthread_attr_getinheritsched",posix_attr_get_inherit}, {"pthread_attr_setinheritsched",posix_attr_set_inherit},
    {"pthread_attr_getschedparam",posix_attr_get_param},
    {"pthread_attr_getschedpolicy",posix_attr_get_policy}, {"pthread_attr_setschedpolicy",posix_attr_set_policy},
    {"pthread_attr_getscope",posix_attr_get_scope}, {"pthread_attr_setscope",posix_attr_set_scope},
    {"pthread_attr_getstacksize",posix_attr_get_stack},
    {"pthread_attr_getstack",posix_attr_get_stack_range}, {"pthread_attr_setstack",posix_attr_set_stack_range},
    {"pthread_attr_getstackaddr",posix_attr_get_stack_address}, {"pthread_attr_setstackaddr",posix_attr_set_stack_address},
    {"pthread_attr_getaffinity_np",posix_attr_get_affinity}, {"pthread_attr_setaffinity_np",posix_attr_set_affinity},
    {"pthread_getaffinity_np",posix_get_affinity}, {"pthread_setaffinity_np",posix_set_affinity},
    {"pthread_detach",posix_detach}, {"pthread_equal",thread_equal}, {"pthread_yield",thread_yield},
    {"pthread_timedjoin_np",posix_timedjoin}, {"pthread_setprio",posix_set_prio},
    {"pthread_getschedparam",posix_get_schedule}, {"pthread_setschedparam",posix_set_schedule},
    {"pthread_rename_np",posix_rename}, {"pthread_set_name_np",posix_set_name}, {"pthread_getname_np",posix_get_name},
    {"pthread_getthreadid_np",thread_id},
    {"pthread_setcancelstate",posix_cancel_state}, {"pthread_setcanceltype",posix_cancel_type},
    {"pthread_testcancel",thread_test_cancel},
};

uintptr_t runtime_thread_resolve(const char *name) {
    static const struct { const char *nid; void *fn; } table[]={
        {"aI+OeCz8xrQ#libkernel",thread_self}, {"EotR8a3ASf4#libkernel",thread_self},
        {"9BcDykPmo1I#libkernel",guest_error},
        {"nsYoNRywwNg#libkernel",attr_init}, {"62KCwEMmzcM#libkernel",attr_destroy},
        {"x1X76arYMxU#libkernel",attr_get}, {"8+s5BzZjxSg#libkernel",attr_affinity},
        {"UTXzJbWhhTE#libkernel",attr_set_stack}, {"-Wreprtu0Qs#libkernel",attr_set_detach},
        {"4+h9EzwKF4I#libkernel",attr_set_policy}, {"DzES9hQF4f4#libkernel",attr_set_param},
        {"3qxgM4ezETA#libkernel",attr_set_affinity}, {"eXbUSpEaTsA#libkernel",attr_set_inherit},
        {"JaRMy+QcpeU#libkernel",attr_get_detach}, {"-fA+7ZlGDQs#libkernel",attr_get_stack},
        {"FXPWHNk8Of0#libkernel",attr_get_param}, {"El+cQ20DynU#libkernel",attr_set_guard},
        {"6UgtwV+0zb4#libkernel",thread_create}, {"onNY9Byn-W8#libkernel",thread_join},
        {"4qGrR6eoP9Y#libkernel",thread_detach}, {"3kg7rT0NQIs#libkernel",thread_exit},
        {"T72hz6ffq08#libkernel",thread_yield}, {"1tKyG7RlMJo#libkernel",thread_get_prio},
        {"W0Hpm2X0uPE#libkernel",thread_set_prio}, {"bt3CTBKmGyI#libkernel",thread_set_affinity}, {"rcrVFJsQWRY#libkernel",thread_get_affinity},
        {"GBUY7ywdULE#libkernel",thread_rename}, {"3PtV6p3QNX4#libkernel",thread_equal},
        {"wtkt-teR1so#libkernel",posix_attr_init}, {"zHchY8ft5pk#libkernel",posix_attr_destroy},
        {"E+tyo3lp5Lw#libkernel",posix_attr_set_detach}, {"2Q0z6rnBrTE#libkernel",posix_attr_set_stack},
        {"euKRgm0Vn2M#libkernel",posix_attr_set_param}, {"OxhIB8LB-PQ#libkernel",posix_create},
        {"Jmi+9w9u0E4#libkernel",posix_create_name}, {"h9CcP3J0oVM#libkernel",posix_join},
        {"FJrT5LuUBAU#libkernel",thread_exit},
    };
    for (size_t i=0;i<sizeof(table)/sizeof(*table);++i)
        if (!strcmp(name,table[i].nid)) return (uintptr_t)table[i].fn;
    return RUNTIME_LOOKUP(exports,name);
}
void runtime_thread_report(void) {
    pthread_mutex_lock(&lock);
    printf("Runtime: guest threads created=%zu, exited=%zu, joined=%zu\n",created,exited,joined_count);
    pthread_mutex_unlock(&lock);
}

