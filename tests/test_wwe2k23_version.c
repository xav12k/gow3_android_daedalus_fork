/* A game with the update: its picture still gets the size of the settings, and the places of the fixes are looked for (src/runtime_wwe2k23.c). */
#include "../src/runtime_wwe2k23.c"
#undef NDEBUG
#include <assert.h>
static unsigned printed;
static uintptr_t patched; static unsigned char patch[64];
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { (void)address; (void)size; (void)hook; assert(!"no hook in another version"); return 0; }
int guest_cpu_ahead(void) { return 0; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { patched=address; memcpy(patch,bytes,size); return 1; }
uint64_t gow3gpu_draw_count(void) { return 0; }
unsigned gow3gpu_frame_limit(void) { return 30; }
void gow3gpu_cap_frame_rate(unsigned fps) { (void)fps; }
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
    enum { SIZE=1<<16 }; unsigned char *game=calloc(SIZE,1);
    setenv("GOW3_GAME_RES","960x540",1); unsetenv("GOW3_SIZE_STATE");
    runtime_wwe2k23_install(game,SIZE); assert(!other_game && !patched); /* another game: nothing at all */
    memcpy(game+0x1234,size_bytes,sizeof(size_bytes)); memcpy(game+0x4000,unpacked_bytes,sizeof(unpacked_bytes)); memcpy(game+SIZE-40,reader_bytes,sizeof(reader_bytes));
    runtime_wwe2k23_install(game,SIZE);
    assert(other_game==game && !image && patched==(uintptr_t)game+0x1234 && !runtime_wwe2k23_in_match());
    uint32_t w, h; memcpy(&w,patch+6,4); memcpy(&h,patch+11,4); assert(w==960 && h==540);
    for (int i=0;i<200 && __atomic_load_n(&printed,__ATOMIC_SEQ_CST)<2;++i) usleep(10000);
    assert(printed==2);
    puts("2K23 version: OK");
    return 0;
}
