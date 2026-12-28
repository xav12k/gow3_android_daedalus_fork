/* A game with the update: its picture still gets the size of the settings, and the places of the fixes are looked for (src/runtime_wwe2k23.c). */
#include "../src/runtime_wwe2k23.c"
#undef NDEBUG
#include <assert.h>
static unsigned printed;
static uintptr_t patched; static unsigned char patch[64]; static unsigned patches;
static struct { uintptr_t address; size_t size; GuestHook hook; } hooks[16]; static unsigned hook_count;
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { assert(hook_count<16); hooks[hook_count].address=address; hooks[hook_count].size=size; hooks[hook_count++].hook=hook; return 1; }
int guest_cpu_ahead(void) { return 0; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { patched=address; ++patches; memcpy(patch,bytes,size); memcpy((void *)address,bytes,size); return 1; }
static uint64_t draws;
uint64_t gow3gpu_draw_count(void) { return draws; }
static unsigned cap;
unsigned gow3gpu_frame_limit(void) { return 60; }
void gow3gpu_cap_frame_rate(unsigned fps) { cap=fps; }
int gow3gpu_renderer_at_30(void) { return 0; }
void runtime_file_totals(uint64_t *count, uint64_t *bytes) { *count=*bytes=0; }
unsigned runtime_cond_wake_all(void) { return 0; }
void runtime_print_code(uint64_t from, uint64_t to) { assert(from<to && to<=other_size); ++printed; }
unsigned runtime_pad_press_count(void) { return 0; }
void runtime_allow_null(void) {}
const char *runtime_file_user_dir(void) { return "/tmp"; }
void *runtime_low_map(size_t size, int prot) { (void)size; (void)prot; return NULL; }
#define FINDS(wanted,bytes,from) do { int ok=0; for (unsigned i=0;i<PLACE_COUNT;++i) if (!strcmp(places[i].name,wanted)) { uint64_t hit=~0u; \
    ok=runtime_wwe2k23_find((bytes)+(from),sizeof(bytes)-(from),places[i].code,&hit,1)==1 && hit==0; } assert(ok); } while (0)
int main(void) {
    const unsigned char code[]={1,2,3,9,2,3,4,2,7,4,2}; uint64_t hits[2];
    assert(runtime_wwe2k23_find(code,sizeof(code),"02 ?? 04",hits,2)==2 && hits[0]==4 && hits[1]==7);
    assert(runtime_wwe2k23_find(code,sizeof(code),"02 ?? 04",hits,1)==2 && hits[0]==4);
    assert(!runtime_wwe2k23_find(code,sizeof(code),"07 04 02 ??",hits,2) && !runtime_wwe2k23_find(code,2,"02 03 04",hits,2));
    /* Every pattern fits what stands in 01.00. */
    FINDS("loop, wider",loop_bytes,0); FINDS("rate switch",lock_bytes,0); FINDS("list",site_bytes,5); FINDS("unpacked",unpacked_bytes,0);
    FINDS("reader",reader_bytes,0); FINDS("chunk",chunk_bytes,0); FINDS("materials",set_materials_bytes,0); FINDS("second",set_second_bytes,0);
    FINDS("bones",bones_bytes,0); FINDS("muscle origin",muscle_origin_bytes,0); FINDS("muscle move",muscle_start_bytes,0);
    FINDS("video opened",video_opened_bytes,0); FINDS("take size",take_size_bytes,0); FINDS("change size",change_size_bytes,0);
    /* Similar places: the best first, too different ones not at all. */
    const unsigned char near[]={9,9,1,2,3,4,5,6,7,8,9,9,1,2,3,0,5,6,7,8,9,9,1,0,0,0,5,6,7,8,9}; unsigned different[4];
    assert(runtime_wwe2k23_similar(near,sizeof(near),"01 02 03 04 05 06 07 08",hits,different,2)==2 && hits[0]==2 && !different[0] && hits[1]==12 && different[1]==1);

    enum { SMALL=1<<16, SIZE=0x3300000, WHOLE=0x5400000 };
    setenv("GOW3_GAME_RES","960x540",1); unsetenv("GOW3_SIZE_STATE"); unsetenv("GOW3_RATE_STATE"); unsetenv("GOW3_REAL_TIME");
    unsigned char *small=calloc(SMALL,1);
    memcpy(small+0x1234,size_bytes,sizeof(size_bytes));
    runtime_wwe2k23_install(small,SMALL); assert(!other_game && !patched && !hook_count); /* another game: nothing at all */

    /* 01.22, as far as its code is known from the logs. */
    unsigned char *game=calloc(WHOLE,1);
#define PUT(at,...) do { const unsigned char b[]={__VA_ARGS__}; memcpy(game+(at),b,sizeof(b)); } while (0)
    PUT(0xace5d3,0x48,0x8b,0x05,0x36,0x6c,0xa3,0x03,0xff,0x05,0xa8,0x27,0x64,0x03);
    PUT(0xace5ed,0xc5,0xfa,0x10,0x05,0x8b,0x46,0x86,0x04);
    PUT(0x1432ea0,0x49,0x83,0xc7,0x08,0x49,0x83,0xc4,0xf8,0x0f,0x84,0x72,0xff,0xff,0xff);
    PUT(0x1432ee7,0x8b,0x05,0x8b,0xfd,0xef,0x03,0x48,0x8d,0x5d,0xd4,0x48,0x89,0xde,0x83,0xf8,0x1e,0x0f,0x94,0xc1,0x83,0xf8,0x19,0x0f,0x94,0xc0);
    /* made up: the size with other registers and order, the output, the switch */
    PUT(0x1b60000,0x81,0x7d,0x98,0x39,0x04,0,0, 0x41,0xb8,0x80,0x07,0,0, 0xb8,0x80,0x0c,0,0, 0x44,0x0f,0x43,0xc0, 0xba,0x38,0x04,0,0, 0xb8,0x08,0x07,0,0);
    PUT(0x1b70000,0x39,0x04,0,0, 0xb8,0x80,0x07,0,0, 0xba,0x38,0x04,0,0); /* no compare in front */
    enum { NUMBERS=0x5332c78 };
    int32_t away;
    for (unsigned i=0;i<sizeof(later_readers)/sizeof(*later_readers);++i) {
        const uint32_t at=later_readers[i].at;
        if (later_readers[i].op==4) PUT(at,0xc5,0xfa,0x10,0x0d); else PUT(at,0x8b,0x05);
        away=(int32_t)(later_readers[i].from-(at+later_readers[i].op+4)); memcpy(game+at+later_readers[i].op,&away,4);
    }
    for (int i=0;i<40;++i) {
        const uint32_t at=0xe00000+(uint32_t)i*64; PUT(at,0x83,0x3d,0,0,0,0,0,0x74,0x37);
        away=(int32_t)(NUMBERS+4-(at+7)); memcpy(game+at+2,&away,4);
    }
    memcpy(game+0x4000,unpacked_bytes,sizeof(unpacked_bytes));
    runtime_wwe2k23_install(game,SIZE);
    assert(other_game==game && image==game && !spot.first && step_known && !numbers_known && patches==4+11 && ours_known && rate_state.plan==NO_PLAN);
    assert(word(game+0x1b60009)==960 && word(game+0x1b6000e)==960 && word(game+0x1b60017)==540 && word(game+0x1b6001c)==540 && word(game+0x1b70005)==1920);
    assert(hook_count==3 && hooks[0].address==(uintptr_t)game+0xace5d3 && hooks[0].size==7 && hooks[1].address==(uintptr_t)game+0x1432ea0 &&
           hooks[2].address==(uintptr_t)game+0x1432ee7);
    away=int_at(0x2c9669f+2); assert(0x2c9669f+6+away==0x5336d88); /* the renderer reads our number */
    GuestRegs regs={0};
    const uint64_t value=0x1122334455; memcpy(game+0x4505210,&value,8);
    hooks[0].hook(&regs); /* the game has not set its numbers: the load, and nothing else */
    assert(regs.gpr[GUEST_RAX]==value && regs.rip==(uintptr_t)game+0xace5da && !numbers_known && !int_at(NUMBERS) && rate_state.plan==NO_PLAN);
    set_int(spot.rate_number,60); hooks[0].hook(&regs); assert(!numbers_known); /* only one of them */
    set_rate(60);
    hooks[0].hook(&regs); assert(numbers_known && rate_state.plan==MATCH_30 && int_at(spot.rate_number)==60);
    unsigned char scene_place[16]; memcpy(scene_place,game+OUR_NUMBER,16);
    for (int i=0;i<16;++i) assert(!scene_place[i]); /* our numbers of 01.00 are something else here */
    /* Pictures of a match at 25 per second: after a few seconds the game runs at 30, and its steps follow the clock. */
    struct timespec time; clock_gettime(CLOCK_MONOTONIC,&time); /* the hook above used the real clock: time never goes back */
    double now=(double)time.tv_sec+1; for (int i=0;i<200;++i) { now+=0.04; draws+=900; next_picture(now); }
    assert(rate_state.is_match && int_at(spot.rate_number)==30 && int_at(spot.rate_lock)==1 && cap==30 && near_to((double)float_at(spot.rate_ms),1000/30.0));
    assert(atomic_load(&steps_seen[2])>50 && atomic_load(&steps_seen[3])>50 && float_at(spot.free_ticks)>=2);
    assert(int_at(spot.our_render)==60 && int_at(spot.our_output)==60 && near_to((double)float_at(spot.our_rate),30));
    /* The ropes: 3 steps are 30 (two) and 60 (one), then the next object, at the end the way out. */
    atomic_store(&rope_steps,3); regs.gpr[GUEST_R15]=0x1000; regs.gpr[GUEST_R12]=16;
    hooks[2].hook(&regs); assert(regs.gpr[GUEST_RAX]==30 && regs.rip==(uintptr_t)game+0x1432eed);
    hooks[1].hook(&regs); assert(regs.gpr[GUEST_RAX]==60 && regs.rip==(uintptr_t)game+0x1432eed && regs.gpr[GUEST_R15]==0x1000);
    hooks[1].hook(&regs); assert(regs.rip==(uintptr_t)game+0x1432eae && regs.gpr[GUEST_R15]==0x1008 && regs.gpr[GUEST_R12]==8);
    hooks[1].hook(&regs); assert(regs.rip==(uintptr_t)game+0x1432e20 && regs.gpr[GUEST_R12]==0);
    assert(runtime_wwe2k23_status()==1 && runtime_wwe2k23_in_match());
    /* Out of the match: 60 again. */
    for (int i=0;i<400;++i) { now+=1/60.0; draws+=50; next_picture(now); }
    assert(!rate_state.is_match && int_at(spot.rate_number)==60 && !int_at(spot.rate_lock) && !cap && float_at(spot.free_ticks)<=0);
    for (int i=0;i<3000 && __atomic_load_n(&printed,__ATOMIC_SEQ_CST)<3;++i) usleep(10000);
    assert(printed>=3);
    puts("2K23 version: OK");
    return 0;
}
