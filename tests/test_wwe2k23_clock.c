/* The clock of a match (src/runtime_wwe2k23.c): whole steps of 1/60 s that add up to the time that passed. */
#include "../src/runtime_wwe2k23.c"
#include <assert.h>
#include <math.h>
#include <sys/mman.h>
#include <unistd.h>
#undef NDEBUG
/* Of the port: here only what the clock needs. */
static GuestHook hooked;
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { assert(address==(uintptr_t)image+LOOP && size==7); hooked=hook; return 1; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { memcpy((void *)address,bytes,size); return 1; }
static uint64_t drawn; static int per_picture; /* what the graphics side counts */
uint64_t gow3gpu_draw_count(void) { return drawn; }
static const double Step=1/60.0;
/* Seconds of the game after ten seconds at `rate` pictures per second, each up to `shake` earlier or later. */
static double play(double rate, double shake, unsigned *most) {
    double behind=0, game=0, real=0;
    *most=0;
    for (int i=0; real<10; ++i) {
        const double passed=1/rate*(1+shake*sin(i*1.7));
        const unsigned steps=runtime_wwe2k23_steps(passed,Step,&behind);
        assert(steps>=1 && steps<=3 && fabs(behind)<=Step+1e-9);
        if (steps>*most) *most=steps;
        game+=steps*Step; real+=passed;
    }
    return game/real*10;
}
static int ours_number(void) { int n; memcpy(&n,image+OUR_NUMBER,4); return n; }
static float ours_rate(void) { float r; memcpy(&r,image+OUR_RATE,4); return r; }
/* Pictures of `us` microseconds: the seconds the game counts, and the real ones. */
static double frames(int count, unsigned us, GuestRegs *regs, double *real, int untouched) {
    double counted=0; struct timespec from,to;
    const FrameRate before=read_rate();
    clock_gettime(CLOCK_MONOTONIC,&from);
    for (int i=0;i<count;++i) {
        usleep(us); drawn+=(uint64_t)per_picture; hooked(regs);
        const FrameRate now=read_rate(); counted+=(double)now.step;
        if (untouched) assert(!memcmp(&now,&before,sizeof(now)));
    }
    clock_gettime(CLOCK_MONOTONIC,&to);
    *real=(double)(to.tv_sec-from.tv_sec)+(double)(to.tv_nsec-from.tv_nsec)/1e9;
    return counted;
}
int main(void) {
    unsigned most;
    const double rates[]={60,55,45,40,33.3,30,25,22,20};
    for (unsigned i=0;i<sizeof(rates)/sizeof(*rates);++i) for (int shaken=0;shaken<2;++shaken) {
        const double seconds=play(rates[i],shaken ? 0.12 : 0,&most);
        printf("%.1f FPS: 10 s are %.2f s in the game, at most %u steps\n",rates[i],seconds,most);
        assert(fabs(seconds-10)<(rates[i]==20 && shaken ? 0.4 : 0.1));
    }
    assert(play(60,0,&most)>9.9 && most==1);  /* as on a PS4 */
    assert(play(30,0,&most)>9.9 && most==2);
    assert(play(10,0,&most)<6 && most==3);    /* too slow: slow motion, not a jump */
    double behind=0.01;
    assert(runtime_wwe2k23_steps(3,Step,&behind)==1 && behind==0);     /* loading */
    assert(runtime_wwe2k23_steps(-1,Step,&behind)==1);
    assert(runtime_wwe2k23_steps(NAN,Step,&behind)==1 && behind==0);

    /* The hook in the main loop, with the memory of the game around it. */
    image=mmap(NULL,0x5500000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    assert(image!=MAP_FAILED);
    code_size=0x5000000;
    follow_the_clock();
    assert(!hooked);                                                     /* another version: left alone */
    memcpy(image+LOOP,loop_bytes,sizeof(loop_bytes));
    static unsigned char settings[0x23d100];
    const uint64_t object=(uintptr_t)settings;
    memcpy(image+LOOP_VALUE,&object,8);
    const int sixty=60, thirty=30; const float step=1/60.0f, rate=60;
    memcpy(image+RATE_NUMBER,&sixty,4); memcpy(image+STEP_VALUE,&step,4); memcpy(image+RATE_FLOAT,&rate,4);
    /* vminss xmm0,xmm0,[1/30] for the list of places, and the two readers of the game. */
    const float limit=1/30.0f; const int32_t to_limit=0x31d7000-(0x1000+8);
    const int32_t to_number=RATE_NUMBER-(0x14011b3+6), to_rate=RATE_FLOAT-(0x2b8a3c4+8);
    memcpy(image+0x31d7000,&limit,4);
    memcpy(image+0x1000,"\xc5\xfa\x5d\x05",4); memcpy(image+0x1004,&to_limit,4);
    memcpy(image+0x14011b3,"\x8b\x05",2); memcpy(image+0x14011b5,&to_number,4);
    memcpy(image+0x2b8a3c4,"\xc5\xfa\x10\x05",4); memcpy(image+0x2b8a3c8,&to_rate,4);
    follow_the_clock();
    assert(hooked);
    int32_t distance;
    memcpy(&distance,image+0x14011b5,4); assert(0x14011b3+6+distance==OUR_NUMBER);
    memcpy(&distance,image+0x2b8a3c8,4); assert(0x2b8a3c4+8+distance==OUR_RATE);
    GuestRegs regs={0};
    /* Menus and loading at 30 pictures per second: the numbers of the game stay as they are. */
    per_picture=200;
    double real, counted=frames(60,33333,&regs,&real,1);
    assert(regs.gpr[GUEST_RAX]==object && regs.rip==(uintptr_t)image+LOOP_NEXT);
    assert(read_rate().number==60 && read_rate().step==step && read_rate().rate==60 && ours_number()==60 && ours_rate()==60);
    /* A match: found within two seconds, then in real time, at 30 and at 22 pictures per second. */
    per_picture=740;
    frames(60,33333,&regs,&real,0);
    counted=frames(40,33333,&regs,&real,0);
    printf("match: %.3f s, the game counted %.3f s\n",real,counted);
    assert(fabs(real-counted)<0.05);
    assert(read_rate().number==60 && read_rate().rate==60);                /* never touched */
    assert(ours_number()==30 && (ours_rate()==30 || ours_rate()==60));
    counted=frames(30,45000,&regs,&real,0);
    printf("slow match: %.3f s, the game counted %.3f s\n",real,counted);
    assert(fabs(real-counted)<0.06);
    /* A scene for which the game chooses 30 itself, at 22 pictures per second. */
    const float third=1/30.0f, thirty_f=30;
    memcpy(image+RATE_NUMBER,&thirty,4); memcpy(image+STEP_VALUE,&third,4); memcpy(image+RATE_FLOAT,&thirty_f,4);
    counted=frames(30,45000,&regs,&real,0);
    printf("scene: %.3f s, the game counted %.3f s\n",real,counted);
    assert(fabs(real-counted)<0.06 && read_rate().number==30 && ours_number()==30);
    /* The next loading: its own step again. */
    per_picture=70;
    frames(40,33333,&regs,&real,0);
    assert(read_rate().number==30 && read_rate().step==third && read_rate().rate==30);
    /* Back to 60, and the pictures of a match come at 60 per second: as on a PS4. */
    per_picture=740;
    memcpy(image+RATE_NUMBER,&sixty,4); memcpy(image+STEP_VALUE,&step,4); memcpy(image+RATE_FLOAT,&rate,4);
    frames(250,10000,&regs,&real,0);
    assert(read_rate().number==60 && read_rate().step==step && ours_number()==60 && ours_rate()==60);
    runtime_wwe2k23_status();
    /* Numbers that are no frame rate: left alone. */
    float value=0; memcpy(image+STEP_VALUE,&value,4);
    frames(3,40000,&regs,&real,0);
    memcpy(&value,image+STEP_VALUE,4); assert(value==0);
    puts("clock ok");
}
