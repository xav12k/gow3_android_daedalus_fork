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
    /* vminss xmm0,xmm0,[1/30] and mov eax,[0x511b3d8] for the list of places. */
    const float limit=1/30.0f; const int32_t to_limit=0x5000100-(0x1000+8), to_rate=RATE_NUMBER-(0x2000+6);
    memcpy(image+0x5000100,&limit,4);
    memcpy(image+0x1000,"\xc5\xfa\x5d\x05",4); memcpy(image+0x1004,&to_limit,4);
    memcpy(image+0x2000,"\x8b\x05",2); memcpy(image+0x2002,&to_rate,4);
    follow_the_clock();
    assert(hooked);
    double counted=0;
    float value;
    struct timespec from,to;
    for (int i=0;i<60;++i) {
        GuestRegs regs={0};
        hooked(&regs);
        assert(regs.gpr[GUEST_RAX]==object && regs.rip==(uintptr_t)image+LOOP_NEXT);
        if (i==20) clock_gettime(CLOCK_MONOTONIC,&from);
        const FrameRate now=read_rate();
        if (i>20) {
            counted+=(double)now.step;
            assert(now.number==30 && fabs((double)(now.step*now.rate)-1)<1e-4);  /* all three say the same */
        }
        if (i<59) usleep(i<40 ? 33333 : 45000);
    }
    clock_gettime(CLOCK_MONOTONIC,&to);
    const double real=(double)(to.tv_sec-from.tv_sec)+(double)(to.tv_nsec-from.tv_nsec)/1e9;
    printf("hook: %.3f s, the game counted %.3f s\n",real,counted);
    assert(fabs(real-counted)<0.04);
    runtime_wwe2k23_status();
    /* A scene for which the game chooses 30 itself, at 22 pictures per second. */
    GuestRegs regs={0};
    const float third=1/30.0f, thirty_f=30;
    memcpy(image+RATE_NUMBER,&thirty,4); memcpy(image+STEP_VALUE,&third,4); memcpy(image+RATE_FLOAT,&thirty_f,4);
    counted=0; clock_gettime(CLOCK_MONOTONIC,&from);
    for (int i=0;i<20;++i) { usleep(45000); hooked(&regs); counted+=(double)read_rate().step; assert(read_rate().number==30); }
    clock_gettime(CLOCK_MONOTONIC,&to);
    const double scene=(double)(to.tv_sec-from.tv_sec)+(double)(to.tv_nsec-from.tv_nsec)/1e9;
    printf("scene: %.3f s, the game counted %.3f s\n",scene,counted);
    assert(fabs(scene-counted)<0.05);
    /* Back to 60, and the pictures come at 60 per second: as on a PS4. */
    memcpy(image+RATE_NUMBER,&sixty,4); memcpy(image+STEP_VALUE,&step,4); memcpy(image+RATE_FLOAT,&rate,4);
    for (int i=0;i<150;++i) { usleep(10000); hooked(&regs); }
    assert(read_rate().number==60 && read_rate().step==step && read_rate().rate==60);
    /* Numbers that are no frame rate: left alone. */
    value=0; memcpy(image+STEP_VALUE,&value,4);
    usleep(40000); hooked(&regs);
    memcpy(&value,image+STEP_VALUE,4); assert(value==0);
    puts("clock ok");
}
