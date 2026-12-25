/* WWE 2K23 (CUSA34179 / CUSA34180, version 01.00): fixes for places where the game relies on
 * timing or data that this port does not reproduce yet. Every fix checks the original bytes, so
 * other games and versions are left alone.
 *
 * Empty list after the title screen: the constructor at 0xce6eb0 takes the global object at
 * 0x40f2728 (it creates the object when there is none) and walks its list (pointer at +0xb0, count
 * at +0xc4) for the entry of type 0x34, without an end check. With an empty list it reads address 0.
 * It copies 0x38 bytes of the entry over default values that it has just written. The hook replaces
 * the whole search: with an entry it continues at the copy, without one behind the copy, so the
 * default values stay.
 *
 * Damaged game data: the resource loader (0xaf7370) unpacks a resource, ignores whether that worked,
 * and calls the reader of its type (the type starts with its four letters, the reader is at +8).
 * With a damaged archive the readers run over garbage and crash. A reader that returns 0 makes the
 * loader mark the resource as failed, so the hooks take that way: after the unpacking the result is
 * kept, before the reader the data must start with the letters of its type, and the model reader
 * (0x2df0440) checks that every chunk stays inside the data. */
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

/* Resource loader: r12 is the request. */
#define UNPACKED 0xaf7483u      /* mov [r12+0x20],rbx: right after the unpacking, its size in r15 */
#define UNPACKED_NEXT 0xaf7488u
#define READER_CALL 0xaf74bau   /* mov rdi,r12; call rax */
#define READER_RETURN 0xaf74bfu
#define REQUEST_DATA 0x20
#define REQUEST_TYPE 0x30
/* Model reader: position in rax, letters of the chunk in edx, data in rbx. */
#define CHUNK 0x2df05d9u        /* cmp edx,'AONE' and the notes of the chunk up to the jle */
#define CHUNK_LOW 0x2df07a0u
#define CHUNK_HIGH 0x2df0612u
#define MODEL_RETURN 0x2df23a7u /* add rsp,0xb8; pops; ret */
#define FOURCC(a,b,c,d) ((uint32_t)(a) | (uint32_t)(b)<<8 | (uint32_t)(c)<<16 | (uint32_t)(d)<<24)

static const unsigned char unpacked_bytes[]={0x49,0x89,0x5c,0x24,0x20, 0x45,0x89,0x7c,0x24,0x4c};
static const unsigned char reader_bytes[]={0x4c,0x89,0xe7, 0xff,0xd0, 0x84,0xc0, 0x0f,0x84,0xa4,0x00,0x00,0x00};
static const unsigned char chunk_bytes[]={
    0x81,0xfa,0x41,0x4f,0x4e,0x45,                  /* cmp edx,'AONE' */
    0x48,0x89,0x8d,0x40,0xff,0xff,0xff,             /* mov [rbp-0xc0],rcx */
    0x89,0x95,0x7c,0xff,0xff,0xff,                  /* mov [rbp-0x84],edx */
    0x8b,0x3c,0x03, 0x48,0x8d,0x44,0x03,0x04,       /* mov edi,[rbx+rax]; lea rax,[rbx+rax+4] */
    0x48,0x89,0x45,0x98, 0x89,0x7d,0xa0,            /* mov [rbp-0x68],rax; mov [rbp-0x60],edi */
    0x48,0x89,0xfe, 0x48,0x89,0xbd,0x58,0xff,0xff,0xff, /* mov rsi,rdi; mov [rbp-0xa8],rdi */
    0xc7,0x45,0xa4,0x00,0x00,0x00,0x00,             /* mov dword [rbp-0x5c],0 */
    0x0f,0x8e,0x8e,0x01,0x00,0x00,                  /* jle CHUNK_LOW */
};
static const unsigned char model_return_bytes[]={0x48,0x81,0xc4,0xb8,0x00,0x00,0x00, 0x5b, 0x41,0x5c, 0x41,0x5d, 0x41,0x5e, 0x41,0x5f, 0x5d, 0xc3};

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
static _Thread_local uint64_t unpack_failed; /* the request, or 0 */
static atomic_uint unpacked_well, skipped;
/* Notes a resource that is left out: all of the first ones, then every hundredth. */
static void note_skipped(uint32_t type, const char *why) {
    const unsigned count=atomic_fetch_add(&skipped,1)+1;
    if (count>40 && count%100) return;
    char letters[5]={0};
    for (int i=0;i<4;++i) { const unsigned char c=(unsigned char)(type>>(8*i)); letters[i]=c>=32 && c<127 ? (char)c : '?'; }
    printf("2K23 damaged data: %s left out (%s), %u so far\n",letters,why,count);
    fflush(stdout);
}
static void unpacked_hook(GuestRegs *regs) {
    const uint64_t data=regs->gpr[GUEST_RBX];
    memcpy((void *)(uintptr_t)(regs->gpr[GUEST_R12]+REQUEST_DATA),&data,8);
    /* The result is the unpacked size. That is only trusted after it was right often enough. */
    const int well=(uint32_t)regs->gpr[GUEST_RAX]==(uint32_t)regs->gpr[GUEST_R15];
    if (well) atomic_fetch_add_explicit(&unpacked_well,1,memory_order_relaxed);
    unpack_failed=!well && atomic_load_explicit(&unpacked_well,memory_order_relaxed)>=50 ? regs->gpr[GUEST_R12] : 0;
    regs->rip=(uintptr_t)image+UNPACKED_NEXT;
}
/* Whether data of this type has to start with the letters of the type. Three types are known; for the others it
 * holds after four resources did and none did not. */
static int lettered_type(uint32_t type, uint32_t start) {
    static struct { atomic_uint type, with, without; } known[64];
    if (type==FOURCC('M','D','L','!') || type==FOURCC('M','T','L','s') || type==FOURCC('T','E','X','!')) return 1;
    for (int i=0;i<64;++i) {
        unsigned expected=0;
        if (atomic_load(&known[i].type)!=type && !atomic_compare_exchange_strong(&known[i].type,&expected,type) && expected!=type) continue;
        if (start==type) { atomic_fetch_add(&known[i].with,1); return 1; }
        const int lettered=atomic_load(&known[i].with)>=4 && !atomic_load(&known[i].without);
        if (!lettered) atomic_fetch_add(&known[i].without,1);
        return lettered;
    }
    return 0;
}
static void reader_hook(GuestRegs *regs) {
    const uint64_t request=regs->gpr[GUEST_R12];
    uint64_t data, type_info; uint32_t type, start=0;
    memcpy(&data,(const void *)(uintptr_t)(request+REQUEST_DATA),8);
    memcpy(&type_info,(const void *)(uintptr_t)(request+REQUEST_TYPE),8);
    memcpy(&type,(const void *)(uintptr_t)type_info,4);
    if (data) memcpy(&start,(const void *)(uintptr_t)data,4);
    const char *why=unpack_failed==request ? "unpacking failed" : lettered_type(type,start) && start!=type ? "wrong start" : NULL;
    unpack_failed=0;
    if (why) {
        note_skipped(type,why);
        regs->gpr[GUEST_RAX]=0;
        regs->rip=(uintptr_t)image+READER_RETURN;
        return;
    }
    const uint64_t back=(uintptr_t)image+READER_RETURN;
    regs->gpr[GUEST_RDI]=request;
    regs->gpr[GUEST_RSP]-=8;
    memcpy((void *)(uintptr_t)regs->gpr[GUEST_RSP],&back,8);
    regs->rip=regs->gpr[GUEST_RAX];
}
static void chunk_hook(GuestRegs *regs) {
    unsigned char *const frame=(unsigned char *)(uintptr_t)regs->gpr[GUEST_RBP];
    const uint32_t letters=(uint32_t)regs->gpr[GUEST_RDX];
    const int32_t at=(int32_t)regs->gpr[GUEST_RAX];
    int32_t last; memcpy(&last,frame-0x80,4); /* size of the data - 4 */
    const uint64_t data=regs->gpr[GUEST_RBX];
    uint32_t length=0;
    int inside=at>=0 && at<=last;
    if (inside) memcpy(&length,(const void *)(uintptr_t)(data+(uint32_t)at),4);
    /* Behind the chunk there is at least the closing one. */
    if (inside && letters!=FOURCC('E','N','D','!')) inside=(int64_t)at+4+length<=last;
    if (!inside) {
        note_skipped(FOURCC('M','D','L','!'),"broken inside");
        /* What the function does before it returns: the memory group of this thread is set back. */
        uint64_t tls; memcpy(&tls,frame-0x70,8);
        memcpy((void *)(uintptr_t)(tls-4),frame-0x7a,2);
        regs->gpr[GUEST_RAX]=0;
        regs->rip=(uintptr_t)image+MODEL_RETURN;
        return;
    }
    const uint64_t position=(uint32_t)at, length64=length, content=data+(uint32_t)at+4;
    memcpy(frame-0xc0,&position,8);
    memcpy(frame-0x84,&letters,4);
    memcpy(frame-0x68,&content,8);
    memcpy(frame-0x60,&length,4);
    memcpy(frame-0xa8,&length64,8);
    memset(frame-0x5c,0,4);
    regs->gpr[GUEST_RCX]=position;
    regs->gpr[GUEST_RAX]=content;
    regs->gpr[GUEST_RDI]=regs->gpr[GUEST_RSI]=length;
    regs->rip=(uintptr_t)image+((int32_t)letters<=0x454e4f41 ? CHUNK_LOW : CHUNK_HIGH);
}
static int same(uint64_t offset, const unsigned char *bytes, size_t size) {
    return offset+size<=code_size && !memcmp(image+offset,bytes,size);
}
void runtime_wwe2k23_install(unsigned char *base, uint64_t size) {
    if (image || size<CHECK+sizeof(site_bytes) || memcmp(base+CHECK,site_bytes,sizeof(site_bytes))) return;
    image=base; code_size=size;
    printf("2K23 fixes: list check %s\n",guest_cpu_hook((uintptr_t)base+SITE,SITE_SIZE,list_hook) ? "installed" : "not installed");
    const int data=same(UNPACKED,unpacked_bytes,sizeof(unpacked_bytes)) && same(READER_CALL,reader_bytes,sizeof(reader_bytes)) &&
        same(CHUNK,chunk_bytes,sizeof(chunk_bytes)) && same(MODEL_RETURN,model_return_bytes,sizeof(model_return_bytes)) &&
        guest_cpu_hook((uintptr_t)base+UNPACKED,5,unpacked_hook) && guest_cpu_hook((uintptr_t)base+READER_CALL,5,reader_hook) &&
        guest_cpu_hook((uintptr_t)base+CHUNK,6,chunk_hook);
    printf("2K23 fixes: damaged data check %s\n",data ? "installed" : "not installed");
}
