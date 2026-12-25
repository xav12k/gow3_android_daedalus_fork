/* The size of the picture (src/runtime_wwe2k23.c): an empty list of the game gets our size, and a size with which the last start
 * ended at once is not tried twice in a row. */
#include "../src/runtime_wwe2k23.c"
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
static int hooks; static uintptr_t hooked; static unsigned char patched[sizeof(size_bytes)];
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { (void)size; (void)hook; ++hooks; hooked=address; return 1; }
int guest_cpu_ahead(void) { return 0; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { (void)address; if (size==sizeof(patched)) memcpy(patched,bytes,size); return 1; }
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
void runtime_print_code(uint64_t from, uint64_t to) { (void)from; (void)to; }

unsigned runtime_cond_wake_all(void) { return 0; }
static void start(const char *size, unsigned width) {
    set_picture_size(size);
    assert(word(patched+6)==width && picture_width==width);
}
int main(void) {
    char path[]="/tmp/size-XXXXXX";
    const int file=mkstemp(path); assert(file>=0); close(file); remove(path);
    setenv("GOW3_SIZE_STATE",path,1);
    code_size=0x3000000;
    image=mmap(NULL,0x5120000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); assert(image!=MAP_FAILED);
    memcpy(image+SIZE_CODE,size_bytes,sizeof(size_bytes));
    memcpy(image+TAKE_SIZE,take_size_bytes,sizeof(take_size_bytes));
    memcpy(image+CHANGE_SIZE,change_size_bytes,sizeof(change_size_bytes));
    start("832x468",832); assert(hooks==2 && hooked==(uintptr_t)image+CHANGE_SIZE);
    start("832x468",960);                          /* it ended at once */
    start("832x468",832); note_size(NULL);         /* tried again, and it ran for half a minute */
    start("832x468",832);
    start("640x360",640);                          /* another size is another try */
    start("960x540",960); start("640x360",960);    /* 960x540 says nothing about it */
    start("640x360",640);

    uint32_t list[8]={0}; const uint64_t at=(uintptr_t)list; int32_t count=0;
    static unsigned char renderer[0x2300];
    GuestRegs regs; memset(&regs,0,sizeof(regs));
    regs.gpr[GUEST_R14]=(uintptr_t)renderer; regs.gpr[GUEST_RBX]=~UINT64_C(0);
    renderer[0x2294]=3;
    take_size_hook(&regs);                         /* the list is not there yet */
    assert(regs.gpr[GUEST_RBX]==3 && regs.rip==(uintptr_t)image+0x2c9c599 && !list[0]);
    memcpy(image+SIZES,&at,8);
    change_size_hook(&regs);
    memcpy(&count,image+SIZE_COUNT,4);
    assert(count==1 && regs.gpr[GUEST_RCX]==1 && list[0]==640 && list[1]==360 && regs.rip==(uintptr_t)image+0x2c9ccfa);
    count=7; memcpy(image+SIZE_COUNT,&count,4);
    change_size_hook(&regs); assert(regs.gpr[GUEST_RCX]==7);
    remove(path);
    puts("PASS: picture size");
    return 0;
}
