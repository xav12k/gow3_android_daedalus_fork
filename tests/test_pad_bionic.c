#define __ANDROID__ 1
#define _GNU_SOURCE
#include <assert.h>
#include <unistd.h>
#include "../src/runtime_pad.c"

static int capture;
static uint32_t published;
int gow3gpu_overlay_captures_input(void) { return capture; }
void gow3gpu_pad_publish(uint32_t buttons) { published=buttons; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}

static void inject(const char *path, const char *tokens) {
    FILE *f=fopen(path,"w");
    assert(f);
    fputs(tokens,f);
    fclose(f);
    usleep(25000);
}

static uint32_t look(PadData *data) { assert(pad_read_state(1,data)==0); return data->buttons; }

int main(void) {

    char path[]="/tmp/gow3-pad-test-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0);
    close(fd);
    setenv("GOW3_PAD_FILE",path,1);
/* No SDL in the Bionic input path. */
    assert(pad_init()==0 && pad_open(1,0,0,NULL)==1);
    PadData data;
    inject(path,"cross l3 touchpad_left");
    assert(pad_read_state(1,&data)==0);
    assert((data.buttons & (BTN_CROSS|BTN_L3|BTN_TOUCHPAD))==(BTN_CROSS|BTN_L3|BTN_TOUCHPAD));
    assert(data.touch_count==1 && data.touches[0].x==480 && data.touches[0].y==471);
    inject(path,"touchpad_right");
    assert(pad_read_state(1,&data)==0 && data.touch_count==1 && data.touches[0].x==1440);
    assert((data.buttons & BTN_TOUCHPAD));
    /* 裸 touchpad 仍默认左侧点击(x=480),与 touchpad_left 一致。 */
    inject(path,"touchpad");
    assert(pad_read_state(1,&data)==0 && data.touch_count==1 && data.touches[0].x==480);
    assert((data.buttons & BTN_TOUCHPAD));
    inject(path,"");
    assert(pad_read_state(1,&data)==0 && data.buttons==0 && data.touch_count==0);

    /* The pad file carries the triggers as numbers: PadBridge omits the l2/r2 tokens whenever the
     * value is above 0, so a file with only l2=/r2= still has to move the analogue axes. */
    inject(path,"l2=128 r2=200");
    assert(pad_read_state(1,&data)==0 && data.l2==128 && data.r2==200);
    inject(path,"l2=999 r2=-5");
    assert(pad_read_state(1,&data)==0 && data.l2==255 && data.r2==0);
    /* 数值扳机越过 30 阈值时与物理手柄一致:模拟量与数字按键位同时有效。 */
    inject(path,"l2=255 r2=255");
    assert(pad_read_state(1,&data)==0 && data.l2==255 && data.r2==255);
    assert((data.buttons & (BTN_L2|BTN_R2))==(BTN_L2|BTN_R2));
    /* 阈值边界:30 不置位、31 置位,保护与 sample_host() 一致的 >30 判定。 */
    inject(path,"l2=30 r2=30");
    assert(pad_read_state(1,&data)==0 && data.l2==30 && data.r2==30);
    assert((data.buttons & (BTN_L2|BTN_R2))==0);
    inject(path,"l2=31 r2=31");
    assert(pad_read_state(1,&data)==0 && data.l2==31 && data.r2==31);
    assert((data.buttons & (BTN_L2|BTN_R2))==(BTN_L2|BTN_R2));
    /* 释放:注入源自身值归零(空文件或 l2=0),注入贡献的模拟量与按键位都被清除。 */
    inject(path,"l2=255");
    assert(pad_read_state(1,&data)==0 && data.l2==255 && (data.buttons & BTN_L2));
    inject(path,"l2=0");
    assert(pad_read_state(1,&data)==0 && data.l2==0 && !(data.buttons & BTN_L2));
    inject(path,"");
    assert(pad_read_state(1,&data)==0 && data.l2==0 && data.r2==0);
    assert((data.buttons & (BTN_L2|BTN_R2))==0);
    /* 二进制 token 仍置位按键位并拉满模拟量(既有路径不回归)。 */
    inject(path,"cross l2 r2");
    assert(pad_read_state(1,&data)==0 && data.l2==255 && data.r2==255);
    assert((data.buttons & BTN_CROSS) && (data.buttons & (BTN_L2|BTN_R2))==(BTN_L2|BTN_R2));
    inject(path,"l2 r2");
    assert(pad_read_state(1,&data)==0 && data.l2==255 && data.r2==255);
    assert((data.buttons & (BTN_L2|BTN_R2))==(BTN_L2|BTN_R2));
    /* overlay 发布只基于 token 按键位:数值注入不进发布,二进制 token 进发布。 */
    inject(path,"l2=255");
    assert(pad_read_state(1,&data)==0 && (published & (BTN_L2|BTN_R2))==0);
    inject(path,"l2");
    assert(pad_read_state(1,&data)==0 && (published & BTN_L2));
    inject(path,"");
    assert(pad_read_state(1,&data)==0 && published==0);

    /* While the overlay holds the input the game stays neutral, but the file is still read and
     * published: on Android that file is the only thing the save list can hear. */
    capture=1;
    inject(path,"cross circle");
    assert(pad_read_state(1,&data)==0);
    assert(data.buttons==0 && data.left_x==128 && data.left_y==128);
    assert(published==(BTN_CROSS|BTN_CIRCLE));
    inject(path,"");
    assert(pad_read_state(1,&data)==0 && published==0);

    /* Cross accepted the dialog and is still held: the game must not see it until it is released. */
    inject(path,"cross");
    assert(pad_read_state(1,&data)==0 && data.buttons==0);
    capture=0;
    assert(pad_read_state(1,&data)==0 && data.buttons==0);
    inject(path,"");
    assert(pad_read_state(1,&data)==0 && data.buttons==0);
    inject(path,"cross");
    assert(pad_read_state(1,&data)==0 && (data.buttons & BTN_CROSS));

    /* Taps the game did not see in time: the counts of PadBridge tell. The counts from before the start are no presses. */
    #define LOOK look(&data)
    inject(path,"+triangle=5 +l2=1 +touchpad=0");
    assert(LOOK==0);
    inject(path,"+triangle=6");                         /* down and up between two looks */
    assert(LOOK==BTN_TRIANGLE && LOOK==BTN_TRIANGLE);   /* and for every look in the same picture */
    usleep(45000);
    assert(LOOK==0);
    usleep(45000);
    assert(LOOK==0);
    inject(path,"triangle +triangle=7");                /* a normal press: held as long as the finger is there */
    assert(LOOK==BTN_TRIANGLE); usleep(45000); assert(LOOK==BTN_TRIANGLE);
    inject(path,"triangle +triangle=8");                /* up and down again between two looks: the game must see both */
    assert(LOOK==0); usleep(45000); assert(LOOK==BTN_TRIANGLE); usleep(45000); assert(LOOK==BTN_TRIANGLE);
    inject(path,"+triangle=9");                         /* up, down, up */
    assert(LOOK==0); usleep(45000); assert(LOOK==BTN_TRIANGLE); usleep(45000); assert(LOOK==0);
    inject(path,"l2=0 +l2=2");
    assert(LOOK==BTN_L2 && data.l2==255); usleep(45000); assert(LOOK==0 && data.l2==0);
    inject(path,"l2=255 +l2=3");
    assert(LOOK==BTN_L2 && data.l2==255); usleep(45000);
    inject(path,"l2=255 +l2=4");
    assert(LOOK==0 && data.l2==0); usleep(45000); assert(LOOK==BTN_L2 && data.l2==255); usleep(45000);
    inject(path,"touchpad_right +touchpad=1 l2=0"); assert(LOOK==BTN_TOUCHPAD); usleep(45000);
    inject(path,"+touchpad=1"); assert(LOOK==0);
    inject(path,"+touchpad=2"); assert(LOOK==BTN_TOUCHPAD && data.touches[0].x==1440); usleep(45000); assert(LOOK==0);
    capture=1; inject(path,"+cross=1"); LOOK; inject(path,"+cross=2"); LOOK; capture=0; assert(LOOK==0 && LOOK==0);

    /* The vibration: two bytes at every change, and again after half a second while it goes on; no reader, no stop. */
    char pipe_path[]="/tmp/gow3-rumble-XXXXXX";
    assert(mkdtemp(pipe_path)); char fifo[64]; snprintf(fifo,sizeof(fifo),"%s/f",pipe_path);
    setenv("GOW3_RUMBLE_FIFO",fifo,1);
    const uint8_t hard[2]={200,90}, none[2]={0,0}; uint8_t got[16];
    assert(pad_vibration(1,hard)==0); /* the app has made none yet */
    assert(mkfifo(fifo,0600)==0);
    usleep(2100000);
    const int in=open(fifo,O_RDWR|O_NONBLOCK); assert(in>=0);
    assert(pad_vibration(1,none)==0 && read(in,got,16)==-1);
    assert(pad_vibration(1,hard)==0 && pad_vibration(1,hard)==0 && read(in,got,16)==2 && got[0]==200 && got[1]==90);
    usleep(510000);
    assert(pad_vibration(1,hard)==0 && read(in,got,16)==2);
    assert(pad_vibration(1,none)==0 && pad_vibration(1,none)==0 && read(in,got,16)==2 && !got[0] && !got[1]);
    close(in); unlink(fifo); rmdir(pipe_path);

    unlink(path);
    puts("PASS: Bionic PadBridge ABI, triggers, touchpad and overlay capture");
    return 0;
}
