/* Videos of the game that do not open (src/runtime_wwe2k23.c): another one of the arena's screens takes their place, and without
 * one they count as played to the end. */
#include "../src/runtime_wwe2k23.c"
#undef NDEBUG
#include <assert.h>
#include <unistd.h>
static char folder[]="/tmp/2k23-videos-XXXXXX"; static int zeros;
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { (void)address; (void)size; (void)hook; return 1; }
int guest_cpu_ahead(void) { return 0; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { (void)address; (void)bytes; (void)size; return 1; }
uint64_t gow3gpu_draw_count(void) { return 0; }
unsigned gow3gpu_frame_limit(void) { return 30; }
void gow3gpu_cap_frame_rate(unsigned fps) { (void)fps; }
int gow3gpu_renderer_at_30(void) { return 0; }
void runtime_file_totals(uint64_t *count, uint64_t *bytes) { *count=*bytes=0; }
unsigned runtime_cond_wake_all(void) { return 0; }
void runtime_print_code(uint64_t from, uint64_t to) { (void)from; (void)to; }
unsigned runtime_pad_press_count(void) { return 0; }
void runtime_allow_null(void) { ++zeros; }
const char *runtime_file_user_dir(void) { return folder; }
void *runtime_low_map(size_t size, int prot) { (void)size; (void)prot; return NULL; }

static _Alignas(16) unsigned char video[0x200]; static uint32_t state;
static uint32_t at(unsigned where) { return word(video+where); }
/* The thread of the videos is done with "open" (order 1 here). Returns where the game goes on. */
static uint64_t opened(const char *name, uint64_t handle, uint64_t *rax) {
    const uint32_t order=1, step=3; GuestRegs r; memset(&r,0,sizeof(r)); state=2;
    if (name) { memset(video,0,sizeof(video)); strcpy((char *)video+VIDEO_NAME,name); memset(video+VIDEO_NAME+VIDEO_NAME_SIZE,0x77,8); }
    memcpy(video+VIDEO_HANDLE,&handle,8); memcpy(video+VIDEO_ORDER,&order,4); memcpy(video+VIDEO_STEP,&step,4);
    r.gpr[GUEST_RBX]=(uintptr_t)video; r.gpr[GUEST_RSI]=(uintptr_t)&state;
    video_hook(&r);
    assert(at(VIDEO_NAME+VIDEO_NAME_SIZE)==0x77777777u);
    if (rax) *rax=r.gpr[GUEST_RAX];
    return r.rip-(uintptr_t)image;
}
static const char *name_now(void) { return (const char *)video+VIDEO_NAME; }
int main(int argc, char **argv) {
    static unsigned char game[16]; image=game; uint64_t rax;
    static const char bad[]="Movies/titantron/ent_0161_0_0_3.bk2", good[]="Movies/titantron/ent_0100_0_0_1.bk2", menu[]="Movies/menu/loop.bk2";
    if (argc>1) { /* the next start knows a well one from the last */
        strcpy(folder,argv[1]);
        assert(opened(bad,0,NULL)==VIDEO_WAIT && !strcmp(name_now(),good) && !zeros);
        return 0;
    }
    assert(mkdtemp(folder));
    /* None known: played to its end. */
    assert(opened(bad,0,&rax)==VIDEO_EVENT && rax==1 && state==VIDEO_PLAYED && zeros==1 && !at(VIDEO_ORDER) && !at(VIDEO_STEP));
    /* Those that open are left alone; one of another folder is no replacement. */
    assert(opened(menu,5,&rax)==VIDEO_OPENED+3 && rax==1 && state==2 && !strcmp(name_now(),menu) && at(VIDEO_STEP)==3);
    assert(opened(bad,0,NULL)==VIDEO_EVENT);
    assert(opened(good,5,&rax)==VIDEO_OPENED+3 && rax==1);
    /* Now the well one is opened instead, with the same order, and the game goes on waiting. */
    assert(opened(bad,0,NULL)==VIDEO_WAIT && !strcmp(name_now(),good) && state==2 && at(VIDEO_ORDER)==1 && at(VIDEO_STEP)==1);
    assert(opened(NULL,9,&rax)==VIDEO_OPENED+3 && rax==1 && state==2);
    /* That one does not open either: no endless loop. */
    assert(opened(bad,0,NULL)==VIDEO_WAIT && opened(NULL,0,NULL)==VIDEO_EVENT && state==VIDEO_PLAYED);
    /* A video of a menu never gets one of the arena's screens. */
    assert(opened(menu,0,NULL)==VIDEO_EVENT && !strcmp(name_now(),menu));
    char command[900]; snprintf(command,sizeof(command),"%s %s",argv[0],folder); assert(!system(command));
    snprintf(command,sizeof(command),"%s/video.txt",folder); unlink(command); rmdir(folder);
    puts("2K23 videos: OK");
    return 0;
}
