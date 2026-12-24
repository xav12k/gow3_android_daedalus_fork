/* WWE 2K23 (CUSA34179 / CUSA34180, version 01.00): fixes for places where the game relies on
 * timing or data that this port does not reproduce yet. Every fix checks the original bytes, so
 * other games and versions are left alone.
 *
 * Empty list after the title screen: the constructor at 0xce6eb0 takes the global object at
 * 0x40f2728 and walks its list (pointer at +0xb0, count at +0xc4) for the entry of type 0x34,
 * without an end check. With an empty list it reads address 0. The same constructor copes with a
 * missing global object: it keeps its default values. The hook gives other threads time to fill the
 * list, and takes that path when the entry is not there. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SITE 0xce6f3cu          /* test r14,r14; je DEFAULTS */
#define SITE_SIZE 5
#define SEARCH 0xce6f41u
#define DEFAULTS 0xce6f9eu
#define LIST_OWNER 0x40f2728u   /* global pointer */
#define LIST_POINTER 0xb0
#define LIST_COUNT 0xc4
#define ENTRY_TYPE 0x2c
#define WANTED_TYPE 0x34
#define WAIT_MS 2000

static const unsigned char site_bytes[]={
    0x4d,0x85,0xf6, 0x74,0x5d,                      /* test r14,r14; je 0xce6f9e */
    0x41,0x8b,0x96,0xc4,0x00,0x00,0x00,             /* mov edx,[r14+0xc4] */
    0x49,0x8b,0x8e,0xb0,0x00,0x00,0x00,             /* mov rcx,[r14+0xb0] */
    0x48,0x8d,0x43,0x68,                            /* lea rax,[rbx+0x68] */
    0x48,0x8d,0x14,0xd5,0xf8,0xff,0xff,0xff,        /* lea rdx,[rdx*8-8] */
    0x0f,0x1f,0x44,0x00,0x00,                       /* nop */
    0x48,0x8b,0x31, 0x83,0x7e,0x2c,0x34,            /* mov rsi,[rcx]; cmp dword [rsi+0x2c],0x34 */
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
/* 1: the entry is there; 0: the list has no such entry. */
static int has_entry(const unsigned char *owner) {
    const uint32_t count=__atomic_load_n((const uint32_t *)(owner+LIST_COUNT),__ATOMIC_ACQUIRE);
    unsigned char *const *entries; memcpy(&entries,owner+LIST_POINTER,8);
    if (!entries || count>0x10000) return 0;
    for (uint32_t i=0;i<count;++i) {
        uint32_t type;
        if (!entries[i]) return 0;
        memcpy(&type,entries[i]+ENTRY_TYPE,4);
        if (type==WANTED_TYPE) return 1;
    }
    return 0;
}
static void dump_code(uint64_t from, uint64_t length) {
    for (uint64_t row=from & ~UINT64_C(15);row<from+length && row+32<=code_size;row+=32) {
        printf("CODE %llx:",(unsigned long long)row);
        for (int k=0;k<32;++k) printf("%02x",image[row+k]);
        printf("\n");
    }
}
/* Who fills the list: the code that uses the global object, for the log. */
static void report(const unsigned char *owner) {
    uint64_t vtable; uint32_t count; memcpy(&vtable,owner,8); memcpy(&count,owner+LIST_COUNT,4);
    printf("2K23 list: owner %p, first word at image offset 0x%llx, count %u\n",(const void *)owner,(unsigned long long)(vtable-(uintptr_t)image),count);
    printf("MEM r14 %llx:",(unsigned long long)(uintptr_t)owner);
    for (int i=0;i<0x200;++i) printf("%02x",owner[i]);
    printf("\n");
    unsigned stores=0, uses=0;
    for (uint64_t i=3;i+4<=code_size;++i) {
        int32_t displacement; memcpy(&displacement,image+i,4);
        if (i+4+(uint64_t)(int64_t)displacement!=LIST_OWNER || (image[i-1] & 0xc7)!=5) continue;
        const unsigned op=image[i-2];
        if (op==0x89) { printf("2K23 list: owner stored at 0x%llx\n",(unsigned long long)i-3); if (stores++<3) dump_code(i>0x280 ? i-0x280 : 0,0x300); continue; }
        if (op!=0x8b) continue;
        /* A use that reaches the list fields soon after. */
        int fields=0;
        for (uint64_t k=i+4;k<i+0x80 && k+4<=code_size;++k) { uint32_t v; memcpy(&v,image+k,4); if (v==LIST_COUNT || v==LIST_POINTER) ++fields; }
        if (fields && uses<40) { printf("2K23 list: used at 0x%llx\n",(unsigned long long)i-3); if (uses++<8) dump_code(i>0x40 ? i-0x40 : 0,0x120); }
    }
    /* Methods that raise the count: inc or add on [reg+0xc4]. */
    unsigned writers=0;
    for (uint64_t i=2;i+4<=code_size && writers<24;++i) {
        uint32_t v; memcpy(&v,image+i,4);
        if (v!=LIST_COUNT) continue;
        const unsigned op=image[i-2], modrm=image[i-1];
        if ((modrm & 0xc0)!=0x80 || !((op==0xff && (modrm & 0x38)==0) || op==0x01 || (op==0x89 && (modrm & 7)!=5 && (modrm & 7)!=4))) continue;
        int pointer=0;
        for (uint64_t k=i>0xa0 ? i-0xa0 : 0;k<i+0xa0 && k+4<=code_size;++k) { uint32_t w; memcpy(&w,image+k,4); if (w==LIST_POINTER) pointer=1; }
        if (pointer) { printf("2K23 list: count written at 0x%llx\n",(unsigned long long)i-2); if (writers++<8) dump_code(i>0xa0 ? i-0xa0 : 0,0x120); }
    }
    fflush(stdout);
}
static void list_hook(GuestRegs *regs) {
    const unsigned char *owner=(const unsigned char *)(uintptr_t)regs->gpr[GUEST_R14];
    static int reported;
    regs->rip=(uintptr_t)image+DEFAULTS;
    if (!owner) return;
    int waited=0;
    while (!has_entry(owner) && waited<WAIT_MS && !reported) { sleep_ms(10); waited+=10; }
    if (has_entry(owner)) {
        if (waited) printf("2K23 list: filled by another thread after %d ms\n",waited);
        regs->rip=(uintptr_t)image+SEARCH;
        return;
    }
    if (!reported) { reported=1; printf("2K23 list: entry 0x%x missing after %d ms, default values used\n",WANTED_TYPE,waited); report(owner); }
}
void runtime_wwe2k23_install(unsigned char *base, uint64_t size) {
    if (image || size<SITE+sizeof(site_bytes) || memcmp(base+SITE,site_bytes,sizeof(site_bytes))) return;
    image=base; code_size=size;
    if (guest_cpu_hook((uintptr_t)base+SITE,SITE_SIZE,list_hook)) { printf("2K23 fixes: list check installed\n"); return; }
    printf("2K23 fixes: list check not installed\n");
}
