/* The clock of the game (src/runtime_wwe2k23.c): whole steps of 1/60 s that add up to the time that passed, and the plans for the
 * game's own 30 pictures per second. The time is made up: nothing here waits. */
#include "../src/runtime_wwe2k23.c"
#include <assert.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#undef NDEBUG
/* Of the port: here only what the clock needs. */
static GuestHook hooked;
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { assert((address==(uintptr_t)image+LOOP && size==7) || (address==(uintptr_t)image+ROPE_NEXT && size==10) || (address==(uintptr_t)image+ROPE_COUNT && size==6)); hooked=hook; return 1; }
int guest_cpu_ahead(void) { return 0; }
void runtime_allow_null(void) {}
void *runtime_low_map(size_t size, int prot) { (void)size; (void)prot; return NULL; }
const char *runtime_file_user_dir(void) { return "/nowhere"; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { memcpy((void *)address,bytes,size); return 1; }
static uint64_t drawn, bytes_read; static unsigned the_limit=30, the_cap, presses; static int told_30; /* what the other parts say */
uint64_t gow3gpu_draw_count(void) { return drawn; }
unsigned gow3gpu_frame_limit(void) { return the_limit; }
void gow3gpu_cap_frame_rate(unsigned fps) { the_cap=fps; }
int gow3gpu_renderer_at_30(void) { return told_30; }
void runtime_file_totals(uint64_t *count, uint64_t *bytes) { *count=bytes_read>>16; *bytes=bytes_read; }
unsigned runtime_cond_wake_all(void) { return 0; }
void runtime_print_code(uint64_t from, uint64_t to) { (void)from; (void)to; }
unsigned runtime_pad_press_count(void) { return presses; }

static const double Step=1/60.0;
/* Seconds of the game after ten seconds at `rate` pictures per second, each up to `shake` earlier or later. */
static double play(double rate, double shake, unsigned *most) {
    double behind=0, pace=0, game=0, real=0;
    *most=0;
    for (int i=0; real<10; ++i) {
        const double passed=1/rate*(1+shake*sin(i*1.7));
        const unsigned steps=runtime_wwe2k23_steps(passed,Step,&behind,&pace);
        assert(steps>=1 && steps<=3 && behind<=Step+1e-9 && behind>=-1.5*Step-1e-9);
        if (steps>*most) *most=steps;
        game+=steps*Step; real+=passed;
    }
    return game/real*10;
}

/* The memory of the game. */
static struct { char bytes[0x880]; } scene;
static void set_kind(int kind) { memcpy(scene.bytes+SCENE_KIND,&kind,4); }
/* The game itself chooses 60 or 30, as at 0xdf3375: with the switch on always 30. */
static void game_sets(int number) { if (number==60 && int_at(RATE_LOCK)) number=30; set_rate(number); }
/* ... and at the places that do not ask. */
static void game_forces(int number) { set_rate(number); }
static int all_numbers(int number) { /* do they all say the same? */
    const int is_30=number==30;
    return int_at(RATE_NUMBER)==number && near_to((double)float_at(RATE_FLOAT),number) && near_to((double)float_at(RATE_MS),1000.0/number) &&
        int_at(RATE_WHOLE_MS)==1000/number && near_to((double)float_at(TICKS),is_30 ? 2 : 1) && near_to((double)float_at(PER_TICK),is_30 ? 0.5 : 1) &&
        int_at(RATE_LIMIT)==(is_30 ? 30 : 0);
}
static double now=1000;
enum { MENU=150, LOADING=70, MATCH=740 };
/* `seconds` at `rate` pictures per second (never more than the limit and the cap allow): what the game counts in seconds, by its
 * step (*stepped), and by a timer that loses 1 with every picture, set to "seconds times frame rate" as at 0xdbc00c (*timed). */
static void pictures(double seconds, double rate, int draws, double mib_per_second, double *stepped, double *timed) {
    double step=0, timer=0;
    for (const double end=now+seconds;now<end;) {
        double most=rate;
        if (the_limit && most>the_limit) most=the_limit;
        if (the_cap && most>the_cap) most=the_cap;
        now+=1/most;
        drawn+=(uint64_t)draws; bytes_read+=(uint64_t)(mib_per_second/most*1048576);
        next_picture(now);
        step+=(double)float_at(STEP_VALUE); timer+=1.0/int_at(RATE_NUMBER);
    }
    if (stepped) *stepped=step/seconds;
    if (timed) *timed=timer/seconds;
}
/* What the ~420 places count, in seconds per second (0xe8d7da). */
static double ticked(double seconds, double rate) {
    double ticks=0;
    for (const double end=now+seconds;now<end;) {
        now+=1/rate; drawn+=MATCH; next_picture(now);
        ticks+=(double)(float_at(FREE_TICKS)>0 && !image[0x511b414] ? float_at(FREE_TICKS) : float_at(TICKS))/60;
    }
    return ticks/seconds;
}
static void quiet_pictures(double seconds, double rate, int draws) { pictures(seconds,rate,draws,0.03,NULL,NULL); }
static const char *state_path;
static const char *state(void) {
    static char word[32];
    FILE *f=fopen(state_path,"r");
    *word=0;
    if (f) { if (!fgets(word,sizeof(word),f)) *word=0; fclose(f); }
    return word;
}
/* From the start to the character selection. */
static void to_the_menu(void) {
    set_kind(2);
    game_sets(60);
    pictures(10,60,20,15,NULL,NULL);
    pictures(30,60,MENU,12,NULL,NULL);
    assert(bytes_read>>20>400);
}

static void limit_30(void) {
    double stepped, timed;
    to_the_menu();
    assert(rate_state.plan==ALWAYS_30 && all_numbers(30) && int_at(RATE_LOCK)==1 && the_cap==30);
    assert(int_at(OUR_OUTPUT)==60 && int_at(OUR_RENDER)==30);                                   /* only the output of the pictures */
    pictures(15,30,LOADING,60,NULL,NULL);
    assert(all_numbers(30) && !strcmp(state(),""));
    pictures(3,20,MATCH,1,NULL,NULL);
    assert(rate_state.is_match && !strcmp(state(),"fine\n"));
    pictures(20,30,MATCH,0.1,&stepped,&timed);
    printf("limit 30, match at 30: steps %.3f, timers %.3f\n",stepped,timed);
    assert(fabs(stepped-1)<0.01 && fabs(timed-1)<0.01);
    assert(int_at(RATE_NUMBER)==30 && int_at(OUR_NUMBER)==30 && float_at(OUR_RATE)==30 && int_at(OUR_RENDER)==60);
    assert(float_at(FREE_TICKS)==2);                                                            /* 1/60 s per picture */
    told_30=1; quiet_pictures(1,30,MATCH); assert(int_at(OUR_RENDER)==30); told_30=0;           /* the speed test */
    pictures(20,25,MATCH,0.1,&stepped,&timed);
    printf("limit 30, match at 25: steps %.3f, timers %.3f\n",stepped,timed);
    assert(fabs(stepped-1)<0.01 && fabs(timed-25/30.0)<0.02 && fabs(ticked(20,25)-1)<0.01);     /* what counts in steps keeps its speed */
    assert(ticked(5,20)>0.99 && ticked(5,12)<0.65);                                             /* down to 20 pictures per second */
    { const float own=1.5f; memcpy(image+FREE_TICKS,&own,4); quiet_pictures(1,30,MATCH); assert(float_at(FREE_TICKS)==own); /* the game's */
      memset(image+FREE_TICKS,0,4); }
    set_kind(1); game_sets(30); quiet_pictures(5,30,MATCH); assert(all_numbers(30)==1 && int_at(OUR_RENDER)==60); /* a scene */
    set_kind(2); game_sets(60); quiet_pictures(1,30,MATCH); assert(all_numbers(30) && int_at(OUR_RENDER)==60);   /* the match goes on: the switch */
    game_forces(60); quiet_pictures(1,30,MATCH); assert(int_at(RATE_NUMBER)==30);               /* in a match also without the switch */
    quiet_pictures(5,30,MENU);
    assert(all_numbers(30) && near_to((double)float_at(STEP_VALUE),1/30.0) && float_at(FREE_TICKS)==0);
    game_forces(60); quiet_pictures(5,30,MENU);
    assert(all_numbers(60) && float_at(STEP_VALUE)==float_at(CONST_60TH) && the_cap==0);        /* in a menu the game keeps what it chose */
    pictures(15,30,LOADING,60,NULL,NULL); pictures(3,20,MATCH,1,NULL,NULL);
    assert(int_at(RATE_NUMBER)==30);
}
static void limit_60_slow_phone(void) {
    double stepped, timed;
    the_limit=60;
    to_the_menu();
    assert(rate_state.plan==MATCH_30 && all_numbers(60) && !int_at(RATE_LOCK) && the_cap==0 && int_at(OUR_OUTPUT)==60);
    pictures(15,30,LOADING,60,NULL,NULL);
    assert(all_numbers(60));
    pictures(12,32,MATCH,0.1,NULL,NULL);
    assert(rate_state.is_match && int_at(RATE_NUMBER)==30 && the_cap==30 && int_at(RATE_LOCK)==1);
    pictures(20,32,MATCH,0.1,&stepped,&timed);
    printf("limit 60, slow phone: steps %.3f, timers %.3f\n",stepped,timed);
    assert(fabs(stepped-1)<0.01 && fabs(timed-1)<0.01);
    quiet_pictures(1.5,60,MENU); assert(all_numbers(30));                                       /* a short cut is no end */
    quiet_pictures(5,60,MENU);
    assert(all_numbers(60) && !int_at(RATE_LOCK) && the_cap==0 && float_at(STEP_VALUE)==float_at(CONST_60TH));
    pictures(15,30,LOADING,60,NULL,NULL);
    assert(all_numbers(60));
    pictures(2.5,32,MATCH,0.1,NULL,NULL);
    assert(int_at(RATE_NUMBER)==30);                                                             /* the next match at once */
}
static void limit_60_fast_phone(void) {
    double stepped, timed;
    the_limit=60;
    to_the_menu();
    pictures(15,30,LOADING,60,NULL,NULL);
    pictures(3,30,MATCH,1,NULL,NULL);                                                            /* the first seconds are slow */
    pictures(20,60,MATCH,0.1,&stepped,&timed);
    printf("limit 60, fast phone: steps %.3f, timers %.3f\n",stepped,timed);
    assert(all_numbers(60) && !int_at(RATE_LOCK) && the_cap==0 && fabs(timed-1)<0.01 && fabs(stepped-1)<0.02);
}
static void stuck_loading(void) { /* the game waits for 60 */
    to_the_menu();
    pictures(5,30,LOADING,40,NULL,NULL);
    const double start=now;
    while (int_at(RATE_NUMBER)==30 && now-start<60) quiet_pictures(0.5,30,LOADING);
    printf("stuck: let go after %.0f s\n",now-start);
    assert(now-start<30 && all_numbers(60) && !int_at(RATE_LOCK) && !strcmp(state(),"stuck\n"));
    pictures(15,30,LOADING,60,NULL,NULL);
    assert(rate_state.plan==MATCH_30 && all_numbers(60) && !strcmp(state(),"stuck\n"));
    pictures(4,30,MATCH,0.1,NULL,NULL);
    assert(int_at(RATE_NUMBER)==30 && int_at(RATE_LOCK)==1 && !strcmp(state(),"stuck\n"));
}
static void after_a_stuck_one(void) { /* the next start: 60 while loading, 30 in the match */
    note_loading("stuck");
    to_the_menu();
    assert(rate_state.plan==MATCH_30 && all_numbers(60));
    pictures(15,30,LOADING,60,NULL,NULL);
    assert(all_numbers(60));
    pictures(3,30,MATCH,0.1,NULL,NULL);
    assert(int_at(RATE_NUMBER)==30);
}
static void waiting_in_a_menu(void) {
    to_the_menu();
    quiet_pictures(27,30,MENU); /* let go and back */
    assert(rate_state.tries==1 && all_numbers(30) && int_at(RATE_LOCK)==1 && rate_state.plan==ALWAYS_30 && !strcmp(state(),"stuck\n"));
    quiet_pictures(600,30,MENU);
    assert(rate_state.tries==4 && all_numbers(30));                                              /* not for ever */
    pictures(10,30,LOADING,60,NULL,NULL);
    assert(!rate_state.tries);
    pictures(3,30,MATCH,0.1,NULL,NULL);
    assert(!strcmp(state(),"fine\n") && rate_state.plan==ALWAYS_30);
}
static void going_on_just_then(void) { /* somebody starts a match in the four seconds */
    to_the_menu();
    while (int_at(RATE_NUMBER)==30) quiet_pictures(0.5,30,MENU);
    ++presses;
    pictures(10,30,LOADING,60,NULL,NULL);
    assert(rate_state.plan==MATCH_30 && all_numbers(60) && strcmp(state(),"stuck\n"));           /* the next start tries again */
}
static void limit_changed(void) {
    to_the_menu();
    the_limit=60;
    quiet_pictures(3,60,MENU);
    assert(rate_state.plan==MATCH_30 && all_numbers(60) && the_cap==0);
}
static void unknown_numbers(void) { /* no frame rate the game could have: left alone */
    const float zero=0;
    rate_state.plan=GAME_RATE;
    game_sets(60); quiet_pictures(5,30,MATCH);
    memcpy(image+STEP_VALUE,&zero,4);
    quiet_pictures(1,30,MATCH);
    assert(float_at(STEP_VALUE)==0 && int_at(RATE_NUMBER)==60 && the_cap==0);
}
static void run(const char *name, void (*test)(void)) {
    printf("-- %s\n",name); fflush(stdout);
    remove(state_path);
    const pid_t child=fork();
    if (!child) { test(); fflush(stdout); _exit(0); }
    int status;
    assert(waitpid(child,&status,0)==child);
    if (!WIFEXITED(status) || WEXITSTATUS(status)) { printf("FAILED: %s\n",name); exit(1); }
}

static void put_load(uint32_t at, const char *op, unsigned op_size, uint32_t place) {
    const int32_t distance=(int32_t)(place-(at+op_size+4));
    memcpy(image+at,op,op_size); memcpy(image+at+op_size,&distance,4);
}
static uint32_t loaded(uint32_t at, unsigned op_size) { return (uint32_t)(int_at(at+op_size)+(int)(at+op_size+4)); }

/* The thread of the ropes as the game has it: `objects` objects, every second one without ropes. Returns the steps all ropes took. */
static unsigned rope_steps_taken(unsigned objects, unsigned *most) {
    GuestRegs regs; memset(&regs,0,sizeof(regs));
    unsigned taken=0;
    regs.gpr[GUEST_R12]=objects*8; regs.gpr[GUEST_R14]=0x1000;
    uint64_t at=ROPE_OBJECT;
    for (unsigned guard=0;at!=ROPE_DONE;++guard) {
        assert(guard<1000);
        if (at==ROPE_OBJECT) at=(regs.gpr[GUEST_R14]-0x1000)/8%2 ? ROPE_NEXT : ROPE_COUNT;
        else if (at==ROPE_COUNT) { rope_count_hook(&regs); at=regs.rip-(uintptr_t)image; }
        else if (at==ROPE_COUNT_NEXT) {
            const unsigned steps=regs.gpr[GUEST_RAX]==30 || regs.gpr[GUEST_RAX]==25 ? 2 : 1;
            taken+=steps; if (steps>*most) *most=steps;
            at=ROPE_NEXT;
        } else { assert(at==ROPE_NEXT); rope_next_hook(&regs); at=regs.rip-(uintptr_t)image; }
    }
    assert(regs.gpr[GUEST_R14]==0x1000+objects*8);
    return taken;
}
static void ropes(void) {
    unsigned most=0;
    the_limit=60; to_the_menu(); quiet_pictures(1,60,MENU);
    assert(rope_steps_taken(5,&most)==3 && most==1);        /* the game's own number */
    pictures(15,30,LOADING,60,NULL,NULL); pictures(12,30,MATCH,0.1,NULL,NULL);
    assert(atomic_load(&rope_steps)==2 && rope_steps_taken(5,&most)==6 && most==2);
    quiet_pictures(5,15,MATCH);
    assert(atomic_load(&rope_steps)==3 && rope_steps_taken(5,&most)==9 && most==2);
    assert(rope_steps_taken(1,&most)==3);
    static const unsigned char next[]={0x49,0x83,0xc6,0x08,0x49,0x83,0xc4,0xf8,0x74,0x86};
    static const unsigned char count[]={0x8b,0x05,0x1f,0xa2,0xd1,0x03,0x48,0x8d,0x5d,0xd4,0x48,0x89,0xde,0x83,0xf8,0x1e,0x0f,0x94,0xc1,0x83,0xf8,0x19,0x0f,0x94,0xc0,0x08,0xc8};
    assert(!install_ropes());                               /* another program: left alone */
    memcpy(image+ROPE_NEXT,next,sizeof(next)); memcpy(image+ROPE_COUNT,count,sizeof(count));
    assert(install_ropes());
}

/* The names of costly things in the game, with the places that use them. */
static void names_of_costly_things(void) {
    static const char *const words[]={"CrowdDensity","Wrestler_Name","g_ShadowMapSize","bloom"};
    uint32_t at=CODE_END+0x100, second=0;
    for (unsigned i=0;i<4;++i) { if (i==2) second=at; strcpy((char *)image+at,words[i]); at+=(uint32_t)strlen(words[i])+1; }
    put_load(0x1000,"\x48\x8d\x0d",3,CODE_END+0x100); put_load(0x2000,"\x4c\x8d\x05",3,second); put_load(0x3000,"\x48\x8d\x3d",3,second);
    put_load(0x4000,"\x48\x8d\x3d",3,CODE_END+0x101); /* the middle of a name */
    char path[]="/tmp/names-XXXXXX", text[4096]="";
    const int file=mkstemp(path), before=dup(1);
    fflush(stdout); assert(file>=0 && before>=0 && dup2(file,1)==1);
    list_names();
    fflush(stdout); assert(dup2(before,1)==1); close(before);
    assert(pread(file,text,sizeof(text)-1,0)>0); close(file); remove(path);
    assert(strstr(text,"Names: 3\n") && strstr(text,"\"CrowdDensity\" 1 0x1000\n") && strstr(text,"\"g_ShadowMapSize\" 2 0x2000 0x3000\n") &&
           strstr(text,"\"bloom\" 0\n") && !strstr(text,"Wrestler"));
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
    { /* pictures that start unevenly but are shown evenly: the same number of steps each */
        double behind=0, pace=0;
        for (int i=0;i<600;++i) { const unsigned steps=runtime_wwe2k23_steps(i%2 ? 0.051 : 0.0157,Step,&behind,&pace); assert(i<30 || steps==2); }
        unsigned long all=0;
        for (int i=0;i<6000;++i) all+=runtime_wwe2k23_steps(0.0325,Step,&behind,&pace); /* a little less than 2: no slow drift */
        assert(fabs((double)all*Step/(6000*0.0325)-1)<0.005);
        unsigned most=0; /* one late picture: at most two pictures with more steps behind it */
        for (int i=0;i<60;++i) runtime_wwe2k23_steps(1/30.0,Step,&behind,&pace);
        runtime_wwe2k23_steps(0.12,Step,&behind,&pace);
        for (int i=0;i<20;++i) most+=runtime_wwe2k23_steps(1/30.0,Step,&behind,&pace)>2;
        assert(most<=2);
    }
    double behind=0.01, pace=2;
    assert(runtime_wwe2k23_steps(3,Step,&behind,&pace)==1 && behind==0 && pace==0);     /* loading */
    assert(runtime_wwe2k23_steps(-1,Step,&behind,&pace)==1);
    assert(runtime_wwe2k23_steps(NAN,Step,&behind,&pace)==1 && behind==0);

    char path[64]="/tmp/match-rate-XXXXXX";
    const int file=mkstemp(path); assert(file>=0); close(file);
    state_path=path; setenv("GOW3_RATE_STATE",path,1);
    image=mmap(NULL,0x5500000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    assert(image!=MAP_FAILED);
    code_size=0x5000000;
    follow_the_clock();
    assert(!hooked);                                                     /* another version: left alone */
    memcpy(image+LOOP,loop_bytes,sizeof(loop_bytes));
    static unsigned char settings[0x23d100];
    const uint64_t object=(uintptr_t)settings, scene_address=(uintptr_t)&scene;
    memcpy(image+LOOP_VALUE,&object,8); memcpy(image+SCENE,&scene_address,8);
    memcpy(image+LOCK_CHECK,lock_bytes,sizeof(lock_bytes));
    set_float(CONST_1,1); set_float(CONST_HALF,0.5f); set_float(CONST_2,2); set_float(CONST_60TH,1/60.0f); set_float(CONST_30TH,1/30.0f);
    for (unsigned i=0;i<sizeof(readers)/sizeof(*readers);++i)
        put_load(readers[i].at,readers[i].op==4 ? "\xc5\xfa\x10\x05" : readers[i].at==0x2c4b913 ? "\x8b\x1d" : "\x8b\x05",readers[i].op,readers[i].from);
    follow_the_clock();
    assert(hooked && rate_state.plan==NO_PLAN);
    for (unsigned i=0;i<sizeof(readers)/sizeof(*readers);++i) assert(loaded(readers[i].at,readers[i].op)==readers[i].to);

    run("limit 30",limit_30);
    run("limit 60, slow phone",limit_60_slow_phone);
    run("limit 60, fast phone",limit_60_fast_phone);
    run("a loading that waits for 60",stuck_loading);
    run("the start after it",after_a_stuck_one);
    run("waiting in a menu",waiting_in_a_menu);
    run("going on just then",going_on_just_then);
    run("the limit is changed",limit_changed);
    run("unknown numbers",unknown_numbers);
    run("names",names_of_costly_things);
    run("ropes",ropes);

    /* The hook itself, with the real time. */
    GuestRegs regs={0};
    hooked(&regs);
    assert(regs.gpr[GUEST_RAX]==object && regs.rip==(uintptr_t)image+LOOP_NEXT);
    runtime_wwe2k23_status();
    remove(path); strcat(path,".code-2"); remove(path);
    puts("clock ok");
}
