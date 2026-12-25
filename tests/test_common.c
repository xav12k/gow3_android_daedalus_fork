/* PS4 functions that games other than God of War III use, called the way a game calls them: found
 * by import ID (src/engine_names.inc), in the guest's calling convention. */
#undef NDEBUG
#define _GNU_SOURCE
#include "runtime.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
static const struct { const char *nid, *symbol; } names[]={
#include "../src/engine_names.inc"
};
static void *find(const char *symbol) {
    for (size_t i=0;i<sizeof(names)/sizeof(*names);++i) if (!strcmp(names[i].symbol,symbol)) {
        uintptr_t f=runtime_resolve(names[i].nid,0);
        if (f) return (void *)f;
    }
    fprintf(stderr,"no function for %s\n",symbol); abort();
}
#define FN(ret,name,...) ((ret (ABI *)(__VA_ARGS__))find(#name))
#define SCE(e) ((int32_t)(0x80020000u|(e)))
#define MIB (UINT64_C(1024)*1024)
typedef struct { int64_t sec, nsec; } Time;
static void nap(int ms) { usleep((useconds_t)ms*1000); }

/* ---- event flags ---- */
static void *flag;
static _Atomic int woken;
static void *flag_waiter(void *wanted) {
    uint64_t seen=0;
    int32_t r=FN(int32_t,sceKernelWaitEventFlag,void *,uint64_t,uint32_t,uint64_t *,uint32_t *)(flag,(uintptr_t)wanted,0x21,&seen,NULL);
    ++woken;
    return (void *)(uintptr_t)(r ? (uint32_t)r : seen);
}
static void event_flags(void) {
    uint64_t seen=0; uint32_t timeout=20000; int32_t waiting=0; pthread_t t; void *r;
    assert(FN(int32_t,sceKernelCreateEventFlag,void **,const char *,uint32_t,uint64_t,const void *)(&flag,"jobs",0x21,1,NULL)==0);
    assert(FN(int32_t,sceKernelPollEventFlag,void *,uint64_t,uint32_t,uint64_t *)(flag,3,0x01,&seen)==SCE(16) && seen==1);
    assert(FN(int32_t,sceKernelPollEventFlag,void *,uint64_t,uint32_t,uint64_t *)(flag,3,0x12,&seen)==0 && seen==1); /* or, clears all */
    assert(FN(int32_t,sceKernelWaitEventFlag,void *,uint64_t,uint32_t,uint64_t *,uint32_t *)(flag,4,0x02,&seen,&timeout)==SCE(60));
    assert(timeout==0 && seen==0);
    assert(FN(int32_t,sceKernelPollEventFlag,void *,uint64_t,uint32_t,uint64_t *)(flag,0,0x02,&seen)==SCE(22));
    /* A waiter for both bits sleeps through one of them, and takes only its own. */
    pthread_create(&t,NULL,flag_waiter,(void *)6);
    nap(20);
    assert(FN(int32_t,sceKernelSetEventFlag,void *,uint64_t)(flag,2)==0); nap(20); assert(!woken);
    assert(FN(int32_t,sceKernelSetEventFlag,void *,uint64_t)(flag,0xc)==0);
    pthread_join(t,&r); assert((uintptr_t)r==0xe);
    assert(FN(int32_t,sceKernelPollEventFlag,void *,uint64_t,uint32_t,uint64_t *)(flag,6,0x02,&seen)==SCE(16) && seen==8);
    assert(FN(int32_t,sceKernelClearEventFlag,void *,uint64_t)(flag,0)==0);
    pthread_create(&t,NULL,flag_waiter,(void *)1);
    nap(20);
    assert(FN(int32_t,sceKernelCancelEventFlag,void *,uint64_t,int32_t *)(flag,0,&waiting)==0 && waiting==1);
    pthread_join(t,&r); assert((uint32_t)(uintptr_t)r==(uint32_t)SCE(85));
    pthread_create(&t,NULL,flag_waiter,(void *)1);
    nap(20);
    assert(FN(int32_t,sceKernelDeleteEventFlag,void *)(flag)==0);
    pthread_join(t,&r); assert((uint32_t)(uintptr_t)r==(uint32_t)SCE(13));
    assert(FN(int32_t,sceKernelSetEventFlag,void *,uint64_t)(flag,1)==SCE(3));
}
/* ---- semaphores, barriers, locks ---- */
static void *sem, *gate;
static void *sem_waiter(void *unused) { (void)unused; return (void *)(intptr_t)FN(int32_t,sem_wait,void **)(&sem); }
static void *gate_waiter(void *unused) { (void)unused; return (void *)(intptr_t)FN(int32_t,scePthreadBarrierWait,void **)(&gate); }
static void waiting(void) {
    int32_t value=-1; pthread_t t; void *r; Time past={1,0};
    assert(FN(int32_t,sem_init,void **,int,uint32_t)(&sem,0,1)==0);
    assert(FN(int32_t,sem_wait,void **)(&sem)==0);
    assert(FN(int32_t,sem_trywait,void **)(&sem)==-1 && *runtime_errno()==35);
    assert(FN(int32_t,sem_timedwait,void **,const Time *)(&sem,&past)==-1 && *runtime_errno()==60);
    assert(FN(int32_t,scePthreadSemTimedwait,void **,uint32_t)(&sem,1000)==SCE(60));
    pthread_create(&t,NULL,sem_waiter,NULL); nap(20);
    assert(FN(int32_t,sem_post,void **)(&sem)==0);
    pthread_join(t,&r); assert(!r);
    assert(FN(int32_t,sem_post,void **)(&sem)==0 && FN(int32_t,sem_getvalue,void **,int32_t *)(&sem,&value)==0 && value==1);
    assert(FN(int32_t,sem_destroy,void **)(&sem)==0 && FN(int32_t,sem_post,void **)(&sem)==-1 && *runtime_errno()==22);

    assert(FN(int32_t,scePthreadBarrierInit,void **,const void *,uint32_t,const char *)(&gate,NULL,2,"gate")==0);
    pthread_create(&t,NULL,gate_waiter,NULL);
    intptr_t mine=FN(int32_t,pthread_barrier_wait,void **)(&gate);
    pthread_join(t,&r); assert((mine==-1 && !r) || (!mine && (intptr_t)r==-1));
    assert(FN(int32_t,pthread_barrier_destroy,void **)(&gate)==0);

    void *lock=NULL, *attr=NULL, *mutex=NULL, *cond=NULL; int32_t clock=0;
    assert(FN(int32_t,scePthreadRwlockattrInit,void **)(&attr)==0 && FN(int32_t,pthread_rwlock_init,void **,void **)(&lock,&attr)==0);
    assert(FN(int32_t,pthread_rwlock_rdlock,void **)(&lock)==0 && FN(int32_t,pthread_rwlock_trywrlock,void **)(&lock)==16);
    assert(FN(int32_t,pthread_rwlock_unlock,void **)(&lock)==0 && FN(int32_t,pthread_rwlock_destroy,void **)(&lock)==0);
    assert(FN(int32_t,pthread_condattr_init,void **)(&attr)==0 && FN(int32_t,pthread_condattr_setclock,void **,int32_t)(&attr,4)==0);
    assert(FN(int32_t,pthread_condattr_getclock,void **,int32_t *)(&attr,&clock)==0 && clock==4);
    typedef int32_t (ABI *TwoHandles)(void **,void **);
    assert(((TwoHandles)runtime_resolve("0TyVk4MSLt0#libkernel",0))(&cond,&attr)==0);           /* pthread_cond_init */
    assert(((TwoHandles)runtime_resolve("ttHNfU+qDBU#libkernel",0))(&mutex,NULL)==0);            /* pthread_mutex_init */
    assert(FN(int32_t,pthread_mutex_timedlock,void **,const Time *)(&mutex,&past)==0);          /* free: the past is no matter */
    assert(FN(int32_t,pthread_cond_reltimedwait_np,void **,void **,uint32_t)(&cond,&mutex,2000)==60); /* on the monotonic clock */
}
/* ---- threads ---- */
static _Atomic int ran;
static ABI void *guest_entry(void *argument) { ran=(int)(intptr_t)argument; return argument; }
static void threads(void) {
    void *attr=NULL, *thread=NULL, *stack=NULL, *result=NULL; uint64_t size=0; int policy=0, prio=0; char name[32]="";
    typedef int32_t (ABI *AttrInit)(void **);
    typedef int32_t (ABI *Create)(void **,void **,void *(ABI *)(void *),void *,const char *);
    typedef int32_t (ABI *Join)(void *,void **);
    assert(((AttrInit)runtime_resolve("nsYoNRywwNg#libkernel",0))(&attr)==0);                    /* scePthreadAttrInit */
    assert(FN(int32_t,pthread_attr_setguardsize,void **,uint64_t)(&attr,8192)==0);
    assert(FN(int32_t,scePthreadAttrGetguardsize,void **,uint64_t *)(&attr,&size)==0 && size==8192);
    assert(FN(int32_t,scePthreadAttrGetstack,void **,void **,uint64_t *)(&attr,&stack,&size)==0 && size>=16384);
    assert(FN(int32_t,pthread_attr_getschedpolicy,void **,int *)(&attr,&policy)==0 && policy==1);
    assert(((Create)runtime_resolve("6UgtwV+0zb4#libkernel",0))(&thread,&attr,guest_entry,(void *)7,"worker")==0);
    assert(FN(int32_t,scePthreadGetname,void *,char *)(thread,name)==0 && !strcmp(name,"worker"));
    assert(FN(int32_t,pthread_setschedparam,void *,int,const int *)(thread,3,&(int){300})==0);
    assert(FN(int32_t,scePthreadGetschedparam,void *,int *,int *)(thread,&policy,&prio)==0 && policy==3 && prio==300);
    assert(((Join)runtime_resolve("onNY9Byn-W8#libkernel",0))(thread,&result)==0 && ran==7 && result==(void *)7);
    assert(FN(int32_t,pthread_setcancelstate,int,int *)(1,&prio)==0 && prio==0);
    assert(FN(int32_t,sched_get_priority_max,int)(1)==256);
    /* __tls_get_addr for the program's own variables. */
    static const char initial[4]={1,2,3,4};
    runtime_set_main_tls(initial,4,64,16);
    runtime_thread_attach_host("test");
}
static ABI void *tls_reader(void *unused) {
    (void)unused;
    const uint64_t index[2]={1,2};
    unsigned char *p=((unsigned char *(ABI *)(const uint64_t *))runtime_resolve("vNe1w4diLCs#libkernel",0))(index);
    return (void *)(uintptr_t)(p[0]|p[1]<<8|p[2]<<16);
}
static void own_tls(void) {
    void *thread=NULL, *result=NULL;
    typedef int32_t (ABI *Create)(void **,void **,void *(ABI *)(void *),void *,const char *);
    typedef int32_t (ABI *Join)(void *,void **);
    assert(((Create)runtime_resolve("6UgtwV+0zb4#libkernel",0))(&thread,NULL,tls_reader,NULL,"tls")==0);
    assert(((Join)runtime_resolve("onNY9Byn-W8#libkernel",0))(thread,&result)==0 && (uintptr_t)result==0x0403);
}
/* ---- memory ---- */
static void memory(void) {
    typedef uint64_t (ABI *Size)(void);
    const uint64_t total=((Size)runtime_resolve("pO96TwzOm5E#libkernel",0))();
    int64_t phys=-1, second=-1; uint64_t at=0, size=0; struct { uint64_t start,end; int32_t type,pad; } info;
    assert(total==5056*MIB);
    assert(FN(int32_t,sceKernelAllocateMainDirectMemory,uint64_t,uint64_t,int,int64_t *)(4*MIB,2*MIB,3,&phys)==0 && phys==0);
    assert(FN(int32_t,sceKernelAllocateMainDirectMemory,uint64_t,uint64_t,int,int64_t *)(MIB,64*MIB,0,&second)==0 && second==(int64_t)(64*MIB));
    assert(FN(int32_t,sceKernelAvailableDirectMemorySize,int64_t,int64_t,uint64_t,uint64_t *,uint64_t *)(0,64*MIB,0,&at,&size)==0);
    assert(at==4*MIB && size==60*MIB);
    assert(FN(int32_t,sceKernelAvailableDirectMemorySize,int64_t,int64_t,uint64_t,uint64_t *,uint64_t *)(0,INT64_MAX,2*MIB,&at,&size)==0);
    assert(at==66*MIB && size==total-66*MIB);
    assert(FN(int32_t,sceKernelAvailableDirectMemorySize,int64_t,int64_t,uint64_t,uint64_t *,uint64_t *)(0,4*MIB,0,&at,&size)==SCE(12));
    assert(FN(int32_t,sceKernelDirectMemoryQuery,uint64_t,int,void *,uint64_t)(5*MIB,0,&info,24)==SCE(13));
    assert(FN(int32_t,sceKernelDirectMemoryQuery,uint64_t,int,void *,uint64_t)(5*MIB,1,&info,24)==0 && info.start==64*MIB && info.end==65*MIB && !info.type);
    unsigned char *p=NULL, *q=NULL;
    assert(FN(int32_t,sceKernelMapDirectMemory2,void **,uint64_t,int,int,int,int64_t,uint64_t)((void **)&p,MIB,10,0x33,0,phys,0)==0 && p);
    p[5]=9;
    assert(FN(int32_t,sceKernelMtypeprotect,const void *,uint64_t,int,int)(p,16384,3,0x11)==0 && p[5]==9);
    assert(FN(int32_t,mprotect,const void *,uint64_t,int)(p,16384,3)==0); p[5]=8;
    assert(FN(int32_t,sceKernelSetVirtualRangeName,const void *,uint64_t,const char *)(p,16384,"name")==0);
    assert(FN(int32_t,sceKernelConfiguredFlexibleMemorySize,uint64_t *)(&size)==0 && size==448*MIB);
    assert(FN(int32_t,sceKernelMmap,void *,uint64_t,int,int,int,int64_t,void **)(NULL,70000,3,0x1002,-1,0,(void **)&q)==0);
    q[69999]=1;
    assert(FN(int32_t,sceKernelAvailableFlexibleMemorySize,uint64_t *)(&size)==0 && size==448*MIB-5*16384);
    assert(FN(int32_t,sceKernelCheckedReleaseDirectMemory,uint64_t,uint64_t)((uint64_t)second,MIB)==0);
}
/* Graphics memory (type 3) in a file, everything else in the memfd: one mapping may cover both, both views of the
 * memory agree, and released memory reads as zero in the next block, whatever its type. */
static uint64_t file_blocks(const char *folder) { /* 512-byte blocks of the open file without a name */
    char path[64], target[512]; uint64_t found=0;
    for (int fd=3;fd<64;++fd) {
        struct stat st;
        snprintf(path,sizeof(path),"/proc/self/fd/%d",fd);
        const ssize_t n=readlink(path,target,sizeof(target)-1);
        if (n<=0) continue;
        target[n]=0;
        if (strstr(target,folder) && !fstat(fd,&st)) found+=(uint64_t)st.st_blocks;
    }
    return found;
}
static void memory_file(const char *file) {
    int64_t graphics=-1, plain=-1, again=-1; unsigned char *p=NULL, *q=NULL;
    assert(FN(int32_t,sceKernelAllocateMainDirectMemory,uint64_t,uint64_t,int,int64_t *)(MIB,MIB,3,&graphics)==0 && graphics==0);
    assert(FN(int32_t,sceKernelAllocateMainDirectMemory,uint64_t,uint64_t,int,int64_t *)(MIB,MIB,0,&plain)==0 && plain==(int64_t)MIB);
    assert(access(file,F_OK) && !file_blocks(file));
    assert(FN(int32_t,sceKernelMapDirectMemory2,void **,uint64_t,int,int,int,int64_t,uint64_t)((void **)&p,2*MIB,3,0x33,0,graphics,0)==0 && p);
    for (uint64_t i=0;i<2*MIB;++i) assert(!p[i]);
    memset(p,0x5a,MIB); memset(p+MIB,0xa5,MIB);
    assert(!msync(p,MIB,MS_SYNC) && file_blocks(file)>=MIB/512 && file_blocks(file)<2*MIB/512);
    assert(runtime_memory_write_backing((uintptr_t)p+MIB-2,"abcd",4)==1 && !memcmp(p+MIB-3,"\x5a""abcd\xa5",6));
    assert(FN(int32_t,mprotect,const void *,uint64_t,int)(p+MIB-16384,32768,1)==0 && p[MIB]=='c');
    assert(FN(int32_t,sceKernelCheckedReleaseDirectMemory,uint64_t,uint64_t)((uint64_t)graphics,2*MIB)==0);
    /* The other way round: the memory of the file becomes plain memory and the reverse. */
    assert(FN(int32_t,sceKernelAllocateMainDirectMemory,uint64_t,uint64_t,int,int64_t *)(MIB+16384,16384,0,&again)==0 && again==0);
    assert(FN(int32_t,sceKernelAllocateMainDirectMemory,uint64_t,uint64_t,int,int64_t *)(MIB,16384,3,&plain)==0 && plain==(int64_t)MIB+16384);
    assert(FN(int32_t,sceKernelMapDirectMemory2,void **,uint64_t,int,int,int,int64_t,uint64_t)((void **)&q,2*MIB+16384,0,0x33,0,again,0)==0 && q);
    for (uint64_t i=0;i<2*MIB+16384;++i) assert(!q[i]);
    q[5]=1; q[2*MIB]=2; assert(runtime_memory_write_backing((uintptr_t)q+2*MIB,"x",1)==1 && q[2*MIB]=='x' && q[5]==1);
    assert(FN(int32_t,sceKernelCheckedReleaseDirectMemory,uint64_t,uint64_t)(0,2*MIB+16384)==0);
    puts("memory file ok");
}
/* ---- files ---- */
typedef struct { int64_t value; uint32_t state; } AioResult;
typedef struct { int64_t offset, size; void *buffer; AioResult *result; int32_t fd; } AioRequest;
static void files(void) {
    typedef int32_t (ABI *Close)(int);
    char a[4]={0}, b[8]={0}; struct { void *base; uint64_t size; } parts[2]={{a,3},{b,7}};
    char point[16]=""; void *map=NULL; int32_t id=0, state=0, done=-1; uint64_t kb=0;
    assert(FN(int32_t,sceAppContentTemporaryDataMount2,uint32_t,char *)(1,point)==0 && !strcmp(point,"/temp0"));
    assert(FN(int32_t,sceAppContentTemporaryDataGetAvailableSpaceKb,const char *,uint64_t *)(point,&kb)==0 && kb);
    int fd=(int)runtime_file_open("/temp0/data.bin",0x602,0644);
    assert(fd>=3);
    struct { const void *base; uint64_t size; } out[2]={{"hello ",6},{"world!",6}};
    assert(FN(int64_t,sceKernelWritev,int,const void *,int)(fd,out,2)==12);
    assert(FN(int64_t,preadv,int,const void *,int,int64_t)(fd,parts,2,1)==10 && !memcmp(a,"ell",3) && !memcmp(b,"o world",7));
    AioResult results[2]={{0}}; char c[5]={0}, d[5]={0};
    AioRequest requests[2]={{0,5,c,&results[0],fd},{6,5,d,&results[1],fd}};
    assert(FN(int32_t,sceKernelAioSubmitReadCommands,const void *,int32_t,int32_t,int32_t *)(requests,2,3,&id)==0 && id>0);
    assert(FN(int32_t,sceKernelAioWaitRequest,int32_t,int32_t *,uint32_t *)(id,&state,NULL)==0 && state==3);
    assert(results[0].value==5 && results[1].state==3 && !memcmp(c,"hello",5) && !memcmp(d,"world",5));
    assert(FN(int32_t,sceKernelAioDeleteRequest,int32_t,int32_t *)(id,&done)==0 && done==0);
    assert(FN(int32_t,sceKernelAioPollRequest,int32_t,int32_t *)(id,&state)==SCE(3));
    requests[0].fd=999;
    assert(FN(int32_t,sceKernelAioSubmitReadCommandsMultiple,const void *,int32_t,int32_t,int32_t *)(requests,1,3,&id)==0);
    assert(FN(int32_t,sceKernelAioPollRequest,int32_t,int32_t *)(id,&state)==0 && state==4 && results[0].value==SCE(9));
    assert(FN(int32_t,sceKernelMmap,void *,uint64_t,int,int,int,int64_t,void **)(NULL,12,1,2,fd,0,&map)==0 && !memcmp(map,"hello world!",12));
    assert(FN(int32_t,sceKernelMmap,void *,uint64_t,int,int,int,int64_t,void **)(NULL,12,3,1,fd,0,&map)==SCE(19)); /* shared, writable */
    ((Close)runtime_resolve("UK2Tl2DWUns#libkernel",0))(fd);
    assert(FN(int32_t,sceAppContentTemporaryDataFormat,const char *)(point)==0 && runtime_file_open("/temp0/data.bin",0,0)<0);
}
/* ---- saves ---- */
static void saves(void) {
    typedef int32_t (ABI *Init)(const void *);
    char in[8]="career", back[8]="";
    struct { void *buffer; uint64_t size; int64_t offset; uint8_t reserved[40]; } data={in,8,100,{0}};
    struct { uint32_t option; int32_t user; uint64_t size, icon; const void *param, *icon_data; uint32_t slot; uint8_t reserved[20]; } setup={0,1,4096,0,0,0,0,{0}};
    struct { uint64_t existed; uint8_t reserved[16]; } result={99,{0}};
    struct { int32_t user, pad; const void *data, *param, *icon; uint32_t count, slot; uint8_t reserved[32]; } set={1,0,&data,0,0,0,0,{0}};
    struct { int32_t user, pad; void *data, *param, *icon; uint32_t slot; uint8_t reserved[28]; } get={1,0,&data,0,0,0,{0}};
    assert(FN(int32_t,sceSaveDataGetSaveDataMemory2,void *)(&get)==(int32_t)0x809f0001);
    ((Init)runtime_resolve("TywrFKCoLGY#libSceSaveData",0))(NULL);
    assert(FN(int32_t,sceSaveDataGetSaveDataMemory2,void *)(&get)==(int32_t)0x809f0012);
    assert(FN(int32_t,sceSaveDataSetupSaveDataMemory2,const void *,void *)(&setup,&result)==0 && result.existed==0);
    assert(FN(int32_t,sceSaveDataSetSaveDataMemory2,const void *)(&set)==0);
    data.buffer=back;
    assert(FN(int32_t,sceSaveDataGetSaveDataMemory2,void *)(&get)==0 && !strcmp(back,"career"));
    assert(FN(int32_t,sceSaveDataSetupSaveDataMemory2,const void *,void *)(&setup,&result)==0 && result.existed==4096);
    assert(FN(int32_t,sceSaveDataGetEventResult,const void *,void *)(NULL,&result)==(int32_t)0x809f0008);
}
/* ---- the console ---- */
static void console(void) {
    static uint64_t param[3]={0x50,0x4942524f,0x05508021};
    int32_t version=0; struct { uint64_t size; char text[28]; uint32_t number; } software={40,"",0};
    runtime_set_procparam(param);
    assert(FN(int32_t,sceKernelGetCompiledSdkVersion,int32_t *)(&version)==0 && version==0x05508021);
    assert(FN(int32_t,sceKernelGetSystemSwVersion,void *)(&software)==0 && !strcmp(software.text,"14.050.001"));
    assert(FN(int32_t,sceKernelIsNeoMode,void)()==0 && FN(int32_t,sceKernelGetCpumode,void)()==0);
    runtime_common_configure(1u<<16); assert(FN(int32_t,sceKernelGetCpumode,void)()==5);
    unsigned char noise[64]={0}, zero[64]={0}, uuid[16];
    assert(FN(int32_t,sceRandomGetRandomNumber,void *,uint64_t)(noise,64)==0 && memcmp(noise,zero,64));
    assert(FN(int32_t,sceRandomGetRandomNumber,void *,uint64_t)(noise,65)==(int32_t)0x817c0016);
    assert(FN(int32_t,sceKernelUuidCreate,unsigned char *)(uuid)==0 && uuid[7]>>4==4 && uuid[8]>>6==2);
    int64_t local=0, utc=0; struct { int32_t west, dst; } zone; void *symbol=param;
    assert(FN(int32_t,sceKernelConvertUtcToLocaltime,int64_t,int64_t *,void *,uint64_t *)(1700000000,&local,NULL,NULL)==0);
    assert(FN(int32_t,sceKernelConvertLocaltimeToUtc,int64_t,int64_t,int64_t *,void *,int32_t *)(local,-1,&utc,&zone,NULL)==0 && utc==1700000000);
    assert(FN(int32_t,sceKernelLoadStartModule,const char *,uint64_t,const void *,uint32_t,const void *,int32_t *)("/app0/x.prx",0,NULL,0,NULL,NULL)==SCE(2));
    assert(FN(int32_t,sceKernelDlsym,int32_t,const char *,void **)(1,"x",&symbol)==SCE(3) && !symbol);
    assert(*(const char *const **)runtime_resolve("+2thxYZ4syk#libkernel",1) && !**(const char *const **)runtime_resolve("+2thxYZ4syk#libkernel",1)); /* environ */
}
static void services(void) {
    uint8_t answer=7; int32_t color=9, result=0;
    assert(FN(int32_t,sceNpGetAccountIdA,int32_t,uint64_t *)(1,NULL)==(int32_t)0x80550006);
    assert(FN(int32_t,sceNpHasSignedUp,int32_t,uint8_t *)(1,&answer)==0 && answer==0);
    assert(FN(int32_t,sceUserServiceGetUserColor,int32_t,int32_t *)(1,&color)==0 && color==0);
    /* A dialog that never finishes would hang the game that opened it. */
    assert(FN(int32_t,sceErrorDialogInitialize,void)()==0 && FN(int32_t,sceErrorDialogOpen,const void *)(&color)==0);
    assert(FN(int32_t,sceErrorDialogUpdateStatus,void)()==3 && FN(int32_t,sceErrorDialogTerminate,void)()==0);
    assert(FN(int32_t,sceSigninDialogGetResult,int32_t *)(&result)==0 && result==1);
}
static void clocks(void) {
    typedef struct { uint16_t year, month, day, hour, minute, second; uint32_t microsecond; } Date;
    typedef int32_t (ABI *ToTick)(const Date *,uint64_t *);
    typedef int32_t (ABI *FromTick)(Date *,const uint64_t *);
    Date d={2024,1,31,12,0,0,0}, r; uint64_t tick=0, next=0, file=0;
    assert(((ToTick)runtime_resolve("8w-H19ip48I#libSceRtc",0))(&d,&tick)==0);
    assert(FN(int32_t,sceRtcTickAddMonths,uint64_t *,const uint64_t *,int32_t)(&next,&tick,1)==0);
    ((FromTick)runtime_resolve("ueega6v3GUw#libSceRtc",0))(&r,&next); assert(r.year==2024 && r.month==2 && r.day==29 && r.hour==12);
    assert(FN(int32_t,sceRtcTickAddYears,uint64_t *,const uint64_t *,int32_t)(&next,&next,-1)==0);
    ((FromTick)runtime_resolve("ueega6v3GUw#libSceRtc",0))(&r,&next); assert(r.year==2023 && r.month==2 && r.day==28);
    assert(FN(int32_t,sceRtcCompareTick,const uint64_t *,const uint64_t *)(&next,&tick)==-1);
    assert(FN(int32_t,sceRtcGetWin32FileTime,const Date *,uint64_t *)(&(Date){1970,1,1,0,0,0,0},&file)==0 && file==UINT64_C(116444736000000000));
    assert(FN(int32_t,sceRtcSetWin32FileTime,Date *,uint64_t)(&r,file)==0 && r.year==1970 && r.month==1 && r.day==1);
}
int main(int argc,char **argv) {
    typedef uint64_t (ABI *Size)(void);
    runtime_start(1);
    if (argc>2 && !strcmp(argv[1],"--split")) { /* a game that asks for this many MiB of flexible memory */
        uint64_t size=0;
        runtime_memory_configure(strtoull(argv[2],NULL,10)*MIB,5248*MIB);
        assert(FN(int32_t,sceKernelConfiguredFlexibleMemorySize,uint64_t *)(&size)==0);
        printf("direct %llu flexible %llu\n",(unsigned long long)(((Size)runtime_resolve("pO96TwzOm5E#libkernel",0))()/MIB),(unsigned long long)(size/MIB));
        return 0;
    }
    if (argc>2 && !strcmp(argv[1],"--memory-file")) {
        setenv("GOW3_MEMORY_FILE",argv[2],1);
        memory_file(argv[2]);
        return 0;
    }
    assert(argc==2);
    runtime_file_configure(argv[1],argv[1]);
    runtime_savedata_configure("TEST00001");
    event_flags(); waiting(); threads(); own_tls(); memory(); files(); saves(); console(); services(); clocks();
    puts("PASS: functions other games use");
    return 0;
}
