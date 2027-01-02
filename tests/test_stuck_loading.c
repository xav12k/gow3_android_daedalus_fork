/* A loading that stands still (src/runtime_wwe2k23.c, src/runtime_mutex.c): it is noticed, the list of the game's steps is
 * read, and every thread that waits on a condition looks again. */
#include "../src/runtime_wwe2k23.c"
#include "../src/runtime_mutex.c"
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { (void)address; (void)size; (void)hook; return 1; }
int guest_cpu_ahead(void) { return 0; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { (void)address; (void)bytes; (void)size; return 1; }
uint64_t gow3gpu_draw_count(void) { return 0; }
unsigned gow3gpu_frame_limit(void) { return 60; }
void gow3gpu_cap_frame_rate(unsigned fps) { (void)fps; }
int gow3gpu_renderer_at_30(void) { return 0; }
void runtime_file_totals(uint64_t *count, uint64_t *bytes) { *count=*bytes=0; }
unsigned runtime_pad_press_count(void) { return 0; }
void runtime_allow_null(void) {}
const char *runtime_file_user_dir(void) { return "/tmp"; }
void *runtime_low_map(size_t size, int prot) { (void)size; (void)prot; return NULL; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) { (void)table; (void)count; (void)nid; return 0; }
static unsigned code_printed;
void runtime_print_code(uint64_t from, uint64_t to) { assert(to<=code_size && from<to); ++code_printed; }

static GuestCond *cond; static GuestMutex *mutex; static int go; static atomic_int asleep, awake;
static void *worker(void *unused) { /* a worker whose wake-up got lost: `go` is set without a signal */
    (void)unused;
    mutex_lock(&mutex);
    ++asleep;
    while (!go) cond_wait(&cond,&mutex);
    ++awake;
    mutex_unlock(&mutex);
    return NULL;
}
static void *busy(void *stop) { /* waits that end by themselves all the time, while others are woken */
    GuestCond *own=NULL; GuestMutex *lock=NULL;
    for (int i=0;!atomic_load((atomic_int *)stop);++i) {
        mutex_lock(&lock); cond_timedwait(&own,&lock,50); mutex_unlock(&lock);
        if (i%16==15) { cond_destroy(&own); own=NULL; }
    }
    cond_destroy(&own); mutex_destroy(&lock);
    return NULL;
}

int main(void) {
    pthread_t threads[8], others[4]; atomic_int stop=0;
    for (int i=0;i<8;++i) assert(!pthread_create(&threads[i],NULL,worker,NULL));
    for (int i=0;i<4;++i) assert(!pthread_create(&others[i],NULL,busy,&stop));
    while (atomic_load(&asleep)<8) usleep(1000);
    usleep(20000);
    mutex_lock(&mutex); go=1; mutex_unlock(&mutex);
    usleep(50000); assert(atomic_load(&awake)==0);
    for (int i=0;i<2000;++i) runtime_cond_wake_all();
    for (int i=0;i<200 && atomic_load(&awake)<8;++i) usleep(10000);
    assert(atomic_load(&awake)==8);
    stop=1;
    for (int i=0;i<8;++i) pthread_join(threads[i],NULL);
    for (int i=0;i<4;++i) pthread_join(others[i],NULL);
    assert(!runtime_cond_wake_all()); /* nobody waits any more */

    /* A frozen match: the event the main thread sleeps on is opened, but only that kind, after it was the same for a second. */
    {
        static unsigned char event[0x20]; const uint64_t at=(uintptr_t)event;
        step_known=1; rate_state.is_match=1;
        unsigned char *before=image; image=mmap(NULL,0x5200000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
        assert(!runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,at+EVENT_COND,at) && !event[EVENT_OPEN]);
        assert(!runtime_wwe2k23_stuck(EVENT_WAIT,0x2dbfa8b,at+EVENT_COND,at) && !event[EVENT_OPEN]);
        assert(!runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,at+EVENT_COND,at) && !event[EVENT_OPEN]);
        assert(runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,at+EVENT_COND,at) && event[EVENT_OPEN]==1);
        event[EVENT_OPEN]=0; rate_state.is_match=0;
        assert(!runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,at+EVENT_COND,at) && !event[EVENT_OPEN]);
        rate_state.is_match=1;
        for (int i=0;i<2;++i) assert(!runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,0x5010,0x5000)); /* no memory there */
        for (int i=0;i<2;++i) assert(!runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,at+8,at));
        /* The same with the update 01.22: its places only, and 01.00's do not count there. */
        const ClockPlaces first=spot; spot=clock_122; event[EVENT_OPEN]=0; step_known=1; rate_state.is_match=1;
        for (int i=0;i<3;++i) assert(!runtime_wwe2k23_stuck(EVENT_WAIT,LIST_CALLED,at+EVENT_COND,at) && !event[EVENT_OPEN]);
        assert(!runtime_wwe2k23_stuck(EVENT_WAIT_122,LIST_CALLED_122,at+EVENT_COND,at) && !event[EVENT_OPEN]);
        assert(runtime_wwe2k23_stuck(EVENT_WAIT_122,LIST_CALLED_122,at+EVENT_COND,at) && event[EVENT_OPEN]==1);
        spot=first;
        munmap(image,0x5200000); image=before; step_known=0; rate_state.is_match=0;
    }

    /* The list: four objects, one switched off, one that is no object of the game, one node behind a bad address. */
    code_size=0x5120000; image=mmap(NULL,0x5200000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    assert(image!=MAP_FAILED);
    static uint64_t list[16], nodes[5][4], tables[2][4], objects[5][TASK_WORDS]; void *p=list;
    memcpy(image+TASK_LIST,&p,8);
    for (int i=0;i<5;++i) { nodes[i][NODE_NEXT/8]=i<4 ? (uintptr_t)nodes[i+1] : (uintptr_t)list+TASK_END; nodes[i][NODE_OBJECT/8]=(uintptr_t)objects[i]; }
    list[TASK_FIRST/8]=(uintptr_t)nodes[0];
    (void)tables;
    for (int i=0;i<2;++i) { const uint64_t f=(uintptr_t)image+0x1000*(uint64_t)(2-i); memcpy(image+0x3000+i*0x100+TASK_CALL,&f,8); }
    for (int i=0;i<5;++i) { objects[i][0]=(uintptr_t)image+0x3000+(uint64_t)(i&1)*0x100; ((uint32_t *)objects[i])[TASK_ON/4]=1; }
    ((uint32_t *)objects[2])[TASK_ON/4]=0; objects[3][0]=0x1234;
    static GameTask tasks[TASKS];
    assert(game_tasks(tasks)==3 && tasks[0].function==0x2000 && tasks[1].function==0x1000 && tasks[2].function==0x2000);
    nodes[1][NODE_NEXT/8]=0xdead0000; assert(game_tasks(tasks)==2); nodes[1][NODE_NEXT/8]=(uintptr_t)nodes[2];

    const uint64_t m=1u<<20;
    assert(!runtime_wwe2k23_watch(1,0,100*m));                                                  /* a menu */
    assert(!runtime_wwe2k23_watch(1,0,100*m));                                                  /* a quiet menu */
    assert(!runtime_wwe2k23_watch(2,0,110*m));                                                  /* loading */
    assert(runtime_wwe2k23_watch(2,0,110*m+99) && code_printed==2);                             /* it stands still */
    assert(runtime_wwe2k23_watch(2,0,110*m+999) && code_printed==2);                            /* the code only once */
    assert(!runtime_wwe2k23_watch(2,0,300*m));                                                  /* it goes on */
    assert(!runtime_wwe2k23_watch(2,1,300*m) && !runtime_wwe2k23_watch(2,1,300*m));             /* a match reads nothing */
    for (int i=0;i<6;++i) assert(runtime_wwe2k23_watch(2,0,300*m));
    assert(!runtime_wwe2k23_watch(2,0,300*m));                                                  /* and gives up at last */
    puts("stuck loading: OK");
    return 0;
}
