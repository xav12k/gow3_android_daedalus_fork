/* WWE 2K23 (CUSA34179 / CUSA34180, version 01.00): fixes for places where the game relies on
 * timing or data that this port does not reproduce yet. Every fix checks the original bytes, so
 * other games and versions are left alone.
 *
 * Empty list after the title screen: the constructor at 0xce6eb0 takes the global object at
 * 0x40f2728 (it creates the object when there is none) and walks its list (pointer at +0xb0, count
 * at +0xc4) for the entry of type 0x34, without an end check. With an empty list it reads address 0.
 * It copies 0x38 bytes of the entry over default values that it has just written. The hook replaces
 * the whole search: with an entry it continues at the copy, without one behind the copy, so the
 * default values stay. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK 0xce6f3cu         /* where site_bytes starts */
#define SITE 0xce6f41u          /* the search; also reached after the object was created */
#define SITE_SIZE 7
#define COPY 0xce6f73u          /* copies from rsi to rax */
#define DEFAULTS 0xce6f85u      /* behind the copy */
#define COPY_TARGET 0x68        /* in the object under construction (rbx) */
#define CLASS_CODE 0xd90000u    /* the methods of the global object, for the complete log */
#define CLASS_CODE_SIZE 0x20000u
#define LIST_OWNER 0x40f2728u   /* global pointer */
#define LIST_POINTER 0xb0
#define LIST_COUNT 0xc4
#define OWNER_SIZE 0x6c8
#define ENTRY_TYPE 0x2c
#define WANTED_TYPE 0x34
#define WAIT_MS 300

static const unsigned char site_bytes[]={
    0x4d,0x85,0xf6, 0x74,0x5d,                      /* test r14,r14; je 0xce6f9e */
    0x41,0x8b,0x96,0xc4,0x00,0x00,0x00,             /* mov edx,[r14+0xc4] */
    0x49,0x8b,0x8e,0xb0,0x00,0x00,0x00,             /* mov rcx,[r14+0xb0] */
    0x48,0x8d,0x43,0x68,                            /* lea rax,[rbx+0x68] */
    0x48,0x8d,0x14,0xd5,0xf8,0xff,0xff,0xff,        /* lea rdx,[rdx*8-8] */
    0x0f,0x1f,0x44,0x00,0x00,                       /* nop */
    0x48,0x8b,0x31, 0x83,0x7e,0x2c,0x34,            /* mov rsi,[rcx]; cmp dword [rsi+0x2c],0x34 */
    0x74,0x0a, 0x48,0x83,0xc1,0x08,                 /* je COPY; add rcx,8 */
    0x48,0x83,0xc2,0xf8, 0xeb,0xed,                 /* add rdx,-8; jmp back */
    0xc5,0xfc,0x10,0x06, 0xc5,0xfc,0x10,0x4e,0x18,  /* COPY: vmovups ymm0,[rsi]; ymm1,[rsi+0x18] */
    0xc5,0xfc,0x11,0x48,0x18, 0xc5,0xfc,0x11,0x00,  /* vmovups [rax+0x18],ymm1; [rax],ymm0 */
    0x0f,0xb7,0x05,                                 /* DEFAULTS: movzx eax,word [...] */
};
static unsigned char *image;
static uint64_t code_size;

static void sleep_ms(int ms) {
#ifdef _WIN32
    compat_sleep_ns((uint64_t)ms*1000000);
#else
    struct timespec t={ms/1000,(ms%1000)*1000000L}; nanosleep(&t,NULL);
#endif
}
/* The entry of the wanted type, or NULL. */
static unsigned char *find_entry(const unsigned char *owner) {
    const uint32_t count=__atomic_load_n((const uint32_t *)(owner+LIST_COUNT),__ATOMIC_ACQUIRE);
    unsigned char *const *entries; memcpy(&entries,owner+LIST_POINTER,8);
    if (!entries || count>0x10000) return NULL;
    for (uint32_t i=0;i<count;++i) {
        uint32_t type;
        if (!entries[i]) return NULL;
        memcpy(&type,entries[i]+ENTRY_TYPE,4);
        if (type==WANTED_TYPE) return entries[i];
    }
    return NULL;
}
/* For the log: the object and the code of its methods, which holds the part that fills the list. */
static void report(const unsigned char *owner) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint64_t vtable; uint32_t count; memcpy(&vtable,owner,8); memcpy(&count,owner+LIST_COUNT,4);
    printf("2K23 list: owner %p, first word at image offset 0x%llx, count %u\n",(const void *)owner,(unsigned long long)(vtable-(uintptr_t)image),count);
    for (int row=0;row<OWNER_SIZE;row+=128) {
        printf("2K23 owner %03x:",row);
        for (int i=row;i<row+128 && i<OWNER_SIZE;++i) printf("%02x",owner[i]);
        printf("\n");
    }
    for (uint64_t row=CLASS_CODE;row<CLASS_CODE+CLASS_CODE_SIZE && row+192<=code_size;row+=192) {
        char text[257];
        for (int i=0;i<64;++i) {
            const unsigned char *b=image+row+i*3; const unsigned v=(unsigned)b[0]<<16 | (unsigned)b[1]<<8 | b[2];
            for (int k=0;k<4;++k) text[i*4+k]=digits[v>>(18-6*k) & 63];
        }
        text[256]=0;
        printf("CODE64 %llx:%s\n",(unsigned long long)row,text);
    }
    fflush(stdout);
}
static void list_hook(GuestRegs *regs) {
    const unsigned char *owner=(const unsigned char *)(uintptr_t)regs->gpr[GUEST_R14];
    static atomic_int reported;
    unsigned char *entry=owner ? find_entry(owner) : NULL;
    if (!entry && owner && !atomic_load(&reported)) {
        int waited=0;
        while (!(entry=find_entry(owner)) && waited<WAIT_MS) { sleep_ms(10); waited+=10; }
        if (entry) printf("2K23 list: filled by another thread after %d ms\n",waited);
        else if (!atomic_exchange(&reported,1)) {
            printf("2K23 list: entry 0x%x missing after %d ms, default values used\n",WANTED_TYPE,waited);
            report(owner);
        }
    }
    if (entry) {
        regs->gpr[GUEST_RSI]=(uintptr_t)entry;
        regs->gpr[GUEST_RAX]=regs->gpr[GUEST_RBX]+COPY_TARGET;
    }
    regs->rip=(uintptr_t)image+(entry ? COPY : DEFAULTS);
}
void runtime_wwe2k23_install(unsigned char *base, uint64_t size) {
    if (image || size<CHECK+sizeof(site_bytes) || memcmp(base+CHECK,site_bytes,sizeof(site_bytes))) return;
    image=base; code_size=size;
    if (guest_cpu_hook((uintptr_t)base+SITE,SITE_SIZE,list_hook)) { printf("2K23 fixes: list check installed\n"); return; }
    printf("2K23 fixes: list check not installed\n");
}
