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
 * (0x2df0440) checks that every chunk stays inside the data.
 *
 * Models with damaged materials: 0x2def330 (model, materials) looks for the closing chunk of the
 * materials without an end check, so it never returns when that resource failed. The next call,
 * 0x2defea0, gets a second resource. Both return at once without a resource (rsi 0): the hooks at
 * their starts take that way for resources that were left out.
 *
 * Wrestlers without a skeleton: 0xf88430 copies 22 bone matrices through a table of pointers, which are
 * null when the model was left out. The hook does the copy and gives missing bones the identity matrix.
 *
 * Stand-ins: a wrestler without a skeleton breaks a lot of code, so a damaged model is replaced by a healthy one
 * where possible. Healthy models with the bones of a wrestler are kept (a few sizes, also as files for the next
 * start). For a damaged model the reader gets the data of the kept one with the nearest size; it copies all that
 * it needs. Its materials are used as well when those of the damaged model are missing.
 *
 * Muscles: 0xe30c40 looks up 120 bones by name (indices from +0x74 on, -1: not there) and reads the matrix of
 * J_Hips without a check, 0xe30e90 moves the bones and would write in front of the matrices. Without J_Hips the
 * first gets the origin and the second does nothing.
 *
 * More code expects the resources that are left out. From the first one on, missing objects read as zeros
 * (runtime_allow_null), and the log names each place. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include "../gpu/gow3gpu.h"
#ifdef __linux__
#include <sys/uio.h>
#include <unistd.h>
#endif
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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
#define READER_RETURN 0xaf74bfu /* test al,al; je READER_FAILED */
#define READER_WELL 0xaf74c7u
#define READER_FAILED 0xaf756bu
#define REQUEST_GROUP 0x5c      /* memory group */
#define MODEL_KEY 0x20          /* of a model object: the first word of its request */
#define REQUEST_DATA 0x20
#define REQUEST_TYPE 0x30
/* Model reader: position in rax, letters of the chunk in edx, data in rbx. */
#define CHUNK 0x2df05d9u        /* cmp edx,'AONE' and the notes of the chunk up to the jle */
#define CHUNK_LOW 0x2df07a0u
#define CHUNK_HIGH 0x2df0612u
#define MODEL_RETURN 0x2df23a7u /* add rsp,0xb8; pops; ret */
/* Copy of a wrestler (rbx) to r14: the loop over the bones. */
#define BONES 0xf88576u         /* mov rax,-0xb0: the start of the loop */
#define BONES_NEXT 0xf885cdu    /* behind it; sets rcx anew */
#define BONE_TABLE 0x398
#define BONE_COPIES 0x190
#define BONE_COUNT 22
/* Muscles of a wrestler: the object is in r15 (constructor) or r14. */
#define MUSCLE_ORIGIN 0xe30e5bu /* mov rax,[r15+0x258]: up to MUSCLE_ORIGIN_NEXT the position of J_Hips goes to +0x260 */
#define MUSCLE_ORIGIN_NEXT 0xe30e80u
#define MUSCLE_MOVE 0xe30ee4u   /* mov rdi,r14: behind the start of the function */
#define MUSCLE_BONES 0x74
#define MUSCLE_SKELETON 0x258
#define MUSCLE_POSITION 0x260
#define SKELETON_MATRICES 0xd0
/* Functions that take a model (rdi) and a resource for it (rsi, may be 0). */
#define SET_MATERIALS 0x2def330u
#define SET_SECOND 0x2defea0u
#define REQUEST_SIZE 0x4c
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
static const unsigned char set_materials_bytes[]={
    0x55, 0x48,0x89,0xe5, 0x41,0x57, 0x41,0x56, 0x41,0x55, 0x41,0x54, 0x53, /* push rbp; mov rbp,rsp; pushes */
    0x48,0x81,0xec,0xe8,0x00,0x00,0x00, 0x48,0x8b,0x0d,0x0d,0x53,0xfb,0x00, /* sub rsp,0xe8; mov rcx,[...] */
    0x48,0x85,0xf6, 0x48,0x8b,0x01, 0x48,0x89,0x45,0xd0,                    /* test rsi,rsi; mov rax,[rcx]; mov [rbp-0x30],rax */
    0x0f,0x84,0x22,0x0b,0x00,0x00,                                          /* je to the return */
};
static const unsigned char set_second_bytes[]={
    0x55, 0x48,0x89,0xe5, 0x41,0x57, 0x41,0x56, 0x41,0x55, 0x41,0x54, 0x53,
    0x48,0x83,0xec,0x48, 0x48,0x8b,0x0d,0xa0,0x47,0xfb,0x00,
    0x48,0x85,0xf6, 0x48,0x8b,0x01, 0x48,0x89,0x45,0xd0,
    0x0f,0x84,0xbd,0x01,0x00,0x00,
};
static const unsigned char model_return_bytes[]={0x48,0x81,0xc4,0xb8,0x00,0x00,0x00, 0x5b, 0x41,0x5c, 0x41,0x5d, 0x41,0x5e, 0x41,0x5f, 0x5d, 0xc3};

static const unsigned char bones_bytes[]={
    0x48,0xc7,0xc0,0x50,0xff,0xff,0xff,0x48,0x8b,0x8b,0x98,0x03,0x00,0x00,0x48,0x8b,
    0x8c,0x01,0xb0,0x00,0x00,0x00,0xc5,0xf8,0x10,0x01,0xc4,0xc1,0x78,0x11,0x84,0xc6,
    0x10,0x07,0x00,0x00,0xc5,0xf8,0x10,0x41,0x10,0xc4,0xc1,0x78,0x11,0x84,0xc6,0x20,
    0x07,0x00,0x00,0xc5,0xf8,0x10,0x41,0x20,0xc4,0xc1,0x78,0x11,0x84,0xc6,0x30,0x07,
    0x00,0x00,0xc5,0xf8,0x10,0x41,0x30,0xc4,0xc1,0x78,0x11,0x84,0xc6,0x40,0x07,0x00,
    0x00,0x48,0x83,0xc0,0x08,0x75,0xb0,0x8b,0x83,0x28,0x07,0x00,0x00,0xb9,0xa0,0x27,
    0x00,0x00
};
static const unsigned char muscle_origin_bytes[]={
    0x49,0x8b,0x87,0x58,0x02,0x00,0x00,0x41,0x8b,0x4f,0x74,0x48,0x8b,0x80,0xd0,0x00,
    0x00,0x00,0x48,0xc1,0xe1,0x06,0xc5,0xf8,0x10,0x44,0x08,0x30,0xc4,0xc1,0x78,0x11,
    0x87,0x60,0x02,0x00,0x00,0x5b,0x41,0x5c,0x41,0x5e,0x41,0x5f,0x5d,0xc3
};
static const unsigned char muscle_start_bytes[]={ /* from 0xe30e90 to MUSCLE_MOVE and the call behind it */
    0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xe4,
    0xe0,0x48,0x81,0xec,0x80,0x02,0x00,0x00,0x48,0x8b,0x05,0xa9,0x37,0xf7,0x02,0x49,
    0x89,0xcc,0x49,0x89,0xd7,0x49,0x89,0xf5,0x49,0x89,0xfe,0x48,0x85,0xc9,0x48,0x8b,
    0x00,0x48,0x89,0x84,0x24,0x60,0x02,0x00,0x00,0x75,0x07,0x4d,0x8b,0xa6,0x58,0x02,
    0x00,0x00,0x4d,0x85,0xed,0x0f,0x84,0xfc,0x9e,0x00,0x00,0x4d,0x85,0xff,0x0f,0x84,
    0x00,0x9f,0x00,0x00,0x4c,0x89,0xf7,0x4c,0x89,0xee,0x4c,0x89,0xfa,0x4c,0x89,0xe1
};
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
    runtime_allow_null();
    const unsigned count=atomic_fetch_add(&skipped,1)+1;
    if (count>40 && count%100) return;
    char letters[5]={0};
    for (int i=0;i<4;++i) { const unsigned char c=(unsigned char)(type>>(8*i)); letters[i]=c>=32 && c<127 ? (char)c : '?'; }
    printf("2K23 damaged data: %s left out (%s), %u so far\n",letters,why,count);
    fflush(stdout);
}
/* The resources that were left out, by the address of the request. */
enum { FAILED=4096 };
static _Atomic uint64_t failed[FAILED];
static atomic_uint failed_count;
static void remember_failed(uint64_t request) {
    for (unsigned i=0;i<FAILED;++i) {
        _Atomic uint64_t *place=&failed[(request/16+i)%FAILED];
        uint64_t empty=0;
        if (atomic_load(place)==request) return;
        if (atomic_compare_exchange_strong(place,&empty,request)) { atomic_fetch_add(&failed_count,1); return; }
    }
}
static _Atomic uint64_t *find_failed(uint64_t request) {
    if (!request || !atomic_load(&failed_count)) return NULL;
    for (unsigned i=0;i<FAILED;++i) {
        _Atomic uint64_t *place=&failed[(request/16+i)%FAILED];
        const uint64_t value=atomic_load(place);
        if (value==request) return place;
        if (!value) return NULL;
    }
    return NULL;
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
/* Damaged places of the archives hold random bytes. What was packed fails to unpack, but some resources are stored as they are and
 * most types have no letters: their readers took the noise for counts and offsets, wrote far behind their memory, and the game waited
 * forever for its broken heap (loading a match of MyRISE, 2026-12-26). The start of a healthy resource has counts, flags and offsets,
 * so zeros and repeated bytes: 256 random bytes have 1 zero and 162 different values, 64 have 0.25 and 57. */
static int is_noise(const unsigned char *data, uint32_t size) {
    const unsigned length=size>=256 ? 256 : 64;
    unsigned zeros=0, high=0, different=0; unsigned char seen[256]={0};
    if (!data || size<64) return 0;
    for (unsigned i=0;i<length;++i) {
        zeros+=!data[i]; high+=data[i]>>7;
        different+=!seen[data[i]]; seen[data[i]]=1;
    }
    return length==256 ? zeros<=7 && different>=142 && high>=92 && high<=164 : zeros<=2 && different>=48 && high>=16 && high<=48;
}
/* Noise only counts as damage on a phone where other resources are damaged for certain, and not for a type that looks like that
 * when nothing is wrong. */
static int noise_type(uint32_t type, int noise) {
    static struct { atomic_uint type, healthy_noise, clean; } known[256];
    for (int i=0;i<256;++i) {
        unsigned expected=0;
        if (atomic_load(&known[i].type)!=type && !atomic_compare_exchange_strong(&known[i].type,&expected,type) && expected!=type) continue;
        if (!noise) { atomic_fetch_add(&known[i].clean,1); return 0; }
        if (!atomic_load(&skipped)) { atomic_fetch_add(&known[i].healthy_noise,1); return 0; }
        return atomic_load(&known[i].healthy_noise)<=atomic_load(&known[i].clean);
    }
    return 0;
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
/* Healthy models with a wrestler's bones, and their materials. */
enum { STANDINS=6, STANDIN_MAX=48<<20, STANDIN_ALL=96<<20, REPLACED=256 };
typedef struct { uint64_t key; uint32_t group, size, material_size; unsigned char *data, *materials; int known, fresh; } Standin;
typedef struct { uint32_t magic, group, size, material_size; uint64_t key; } StandinFile;
static Standin standins[STANDINS];
static int standin_count;
static size_t standin_bytes;
static struct { uint64_t key; int standin; } replaced[REPLACED]; /* models that got a stand-in, by key */
static unsigned replaced_count;
static pthread_mutex_t standin_lock=PTHREAD_MUTEX_INITIALIZER;
static _Thread_local struct { uint64_t request, data; uint32_t size; } swapped; /* the request that reads a stand-in now */

/* Room for materials: the hook of the materials gives the game a request with their address and size, in front. */
enum { REQUEST_BYTES=128 };
static unsigned char *materials_room(uint32_t size) {
    unsigned char *room=runtime_low_map((size_t)size+REQUEST_BYTES,3);
    if (!room) return NULL;
    const uint64_t data=(uintptr_t)room+REQUEST_BYTES;
    memcpy(room+REQUEST_DATA,&data,8);
    memcpy(room+REQUEST_SIZE,&size,4);
    return room+REQUEST_BYTES;
}
static uint32_t word(const unsigned char *at) { uint32_t v; memcpy(&v,at,4); return v; }
static uint32_t request_size(uint64_t request) { return word((const unsigned char *)(uintptr_t)(request+REQUEST_SIZE)); }
static uint64_t request_key(uint64_t request) { uint64_t v; memcpy(&v,(const void *)(uintptr_t)request,8); return v; }
static uint32_t request_group(uint64_t request) { uint16_t v; memcpy(&v,(const void *)(uintptr_t)(request+REQUEST_GROUP),2); return v; }
/* A chunk of a model: letters, length, content; from 0x24 on, up to END!. NULL: not there, or the data is broken. */
static const unsigned char *model_chunk(const unsigned char *data, uint32_t size, uint32_t letters, uint32_t *length) {
    for (uint64_t at=0x24;at+8<=size;) {
        const uint32_t kind=word(data+at), bytes=word(data+at+4);
        if (at+8+bytes>size) return NULL;
        if (kind==letters) { *length=bytes; return data+at+8; }
        if (kind==FOURCC('E','N','D','!')) return NULL;
        at+=8+(uint64_t)bytes;
    }
    return NULL;
}
/* The number of bones when these are all bones that the game needs of a wrestler, or 0. `name`: the first text. */
static int wrestler_bones(const unsigned char *data, uint32_t size, char name[32]) {
    static const char *const needed[]={"J_Hips","J_Spine1","J_Chest","J_Neck","J_Head"};
    uint32_t text_size=0, bone_size=0; unsigned found=0;
    name[0]=0;
    const unsigned char *text=model_chunk(data,size,FOURCC('T','E','X','T'),&text_size);
    const unsigned char *bones=model_chunk(data,size,FOURCC('B','O','N','E'),&bone_size);
    if (!text || text_size<8) return 0;
    const uint64_t first=4+(uint64_t)word(text)*4; /* count, offsets, texts */
    for (uint64_t at=first;at<text_size;) {
        const char *entry=(const char *)text+at;
        const size_t length=strnlen(entry,(size_t)(text_size-at));
        if (at==first) snprintf(name,32,"%.*s",(int)(length<31 ? length : 31),entry);
        for (unsigned i=0;i<sizeof(needed)/sizeof(*needed);++i)
            if (length==strlen(needed[i]) && !strncasecmp(entry,needed[i],length)) found|=1u<<i;
        at+=length+1;
    }
    for (char *c=name;*c;++c) if (*c<32 || *c>126) *c='?';
    return found==(1u<<(sizeof(needed)/sizeof(*needed)))-1 && bones && bone_size>=8 ? (int)word(bones+4) : 0;
}
static void standin_path(int i, char *path, size_t size) { snprintf(path,size,"%s/standin%d.bin",runtime_file_user_dir(),i); }
static void standin_save(int i) {
    const Standin *s=&standins[i];
    const StandinFile head={FOURCC('S','2','3','M'),s->group,s->size,s->materials ? s->material_size : 0,s->key};
    char path[700], part[720];
    standin_path(i,path,sizeof(path));
    snprintf(part,sizeof(part),"%s.part",path);
    FILE *f=fopen(part,"wb");
    if (!f) return;
    int well=fwrite(&head,sizeof(head),1,f)==1 && fwrite(s->data,1,s->size,f)==s->size;
    if (well && head.material_size) well=fwrite(s->materials,1,head.material_size,f)==head.material_size;
    if (fclose(f)) well=0;
    if (!well || rename(part,path)) remove(part);
}
static int texts_known(const unsigned char *model, uint32_t model_size, const unsigned char *data, uint32_t size);
static void standins_load(void) {
    static int done;
    if (done) return;
    done=1;
    for (int i=0;i<STANDINS && standin_count<STANDINS;++i) {
        char path[700], name[32]; StandinFile head;
        standin_path(i,path,sizeof(path));
        FILE *f=fopen(path,"rb");
        if (!f) continue;
        Standin s={0};
        if (fread(&head,sizeof(head),1,f)==1 && head.magic==FOURCC('S','2','3','M') && head.size && head.size<=STANDIN_MAX &&
            head.material_size<=STANDIN_MAX && standin_bytes+head.size+head.material_size<=STANDIN_ALL &&
            (s.data=runtime_low_map(head.size,3))!=NULL && fread(s.data,1,head.size,f)==head.size &&
            wrestler_bones(s.data,head.size,name)) {
            s.key=head.key; s.group=head.group; s.size=head.size;
            if (head.material_size && (s.materials=materials_room(head.material_size))!=NULL) {
                if (fread(s.materials,1,head.material_size,f)==head.material_size) {
                    s.material_size=head.material_size;
                    s.known=texts_known(s.data,s.size,s.materials,s.material_size);
                }
                else s.materials=NULL;
            }
            standin_bytes+=(size_t)head.size+head.material_size;
            standins[standin_count++]=s;
            printf("2K23 stand-in: %s from the last start, %u bytes, materials %u\n",name,s.size,s.material_size);
        }
        fclose(f);
    }
}
/* Materials that were read well, whoever's they are: a stand-in or a wrestler with damaged materials gets the ones
 * that know the names of its parts. */
enum { POOL=160, POOL_ROOM=32768-REQUEST_BYTES, PART_BYTES=0xf0, PART_NAME=0x70, PART_MATERIALS=0xb0, PARTS_MAX=512,
       MODEL_PART_COUNT=0x8c, MODEL_PARTS=0xa0 };
typedef struct { unsigned char *data; uint32_t size, check; int used; } Materials;
static Materials pool[POOL];
static int pool_count, pool_next;
static int same_letter(unsigned char a, unsigned char b) {
    if (a>='A' && a<='Z') a+=32;
    if (b>='A' && b<='Z') b+=32;
    return a==b;
}
static int name_letter(unsigned char c) { return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_'; }
/* Whether the data has this name as a whole word; capital letters do not matter, as for the game. */
static int has_name(const unsigned char *data, uint32_t size, const char *name) {
    const size_t length=strlen(name);
    if (!length || length>size) return 0;
    for (uint32_t at=0;at+length<=size;++at) {
        size_t i=0;
        while (i<length && same_letter(data[at+i],(unsigned char)name[i])) ++i;
        if (i==length && (at+length==size || !name_letter(data[at+length])) && (!at || !name_letter(data[at-1]))) return 1;
    }
    return 0;
}
static uint32_t name_hash(const unsigned char *name, size_t length) {
    uint32_t hash=2166136261u;
    for (size_t i=0;i<length;++i) hash=(hash^(name[i]>='A' && name[i]<='Z' ? name[i]+32u : name[i]))*16777619u;
    return hash ? hash : 1;
}
/* How many texts of a model (bones, parts, ...) these materials know. A model has hundreds of texts, so the words of
 * the materials go into a table first. */
static int texts_known(const unsigned char *model, uint32_t model_size, const unsigned char *data, uint32_t size) {
    enum { WORDS=8192 };
    uint32_t text_size=0, words=0; int known=0;
    const unsigned char *text=model_chunk(model,model_size,FOURCC('T','E','X','T'),&text_size);
    uint32_t *table=text && text_size>=8 ? calloc(WORDS,sizeof(*table)) : NULL;
    if (!table) return 0;
    for (uint32_t at=0;at<size && words<WORDS/2;) {
        uint32_t end=at;
        while (end<size && name_letter(data[end])) ++end;
        if (end-at>=3) {
            const uint32_t hash=name_hash(data+at,end-at); uint32_t place=hash%WORDS;
            while (table[place] && table[place]!=hash) place=(place+1)%WORDS;
            if (!table[place]) { table[place]=hash; ++words; }
        }
        at=end+1;
    }
    for (uint64_t at=4+(uint64_t)word(text)*4;at<text_size;) {
        const size_t length=strnlen((const char *)text+at,(size_t)(text_size-at));
        if (at+length>=text_size) break;
        if (length>=3) {
            const uint32_t hash=name_hash(text+at,length); uint32_t place=hash%WORDS;
            while (table[place] && table[place]!=hash) place=(place+1)%WORDS;
            known+=table[place]!=0;
        }
        at+=length+1;
    }
    free(table);
    return known;
}
/* Gives a stand-in these materials when they know more of its texts than the ones it has. Under the lock. */
static void standin_bind(int i, const unsigned char *data, uint32_t size) {
    Standin *s=&standins[i];
    const int known=texts_known(s->data,s->size,data,size);
    if (known<=s->known || standin_bytes+size>STANDIN_ALL) return;
    unsigned char *copy=materials_room(size);
    if (!copy) return;
    memcpy(copy,data,size);
    s->materials=copy; s->material_size=size; s->known=known; standin_bytes+=size;
    standin_save(i);
    printf("2K23 stand-in: %d of %u bytes has materials that know %d of its names\n",i,s->size,known);
}
static void pool_offer(const unsigned char *data, uint32_t size) {
    if (!data || size<12 || size>POOL_ROOM) return;
    uint32_t check=2166136261u;
    for (uint32_t i=0;i<size;++i) check=(check^data[i])*16777619u;
    pthread_mutex_lock(&standin_lock);
    int place=-1;
    for (int i=0;i<pool_count;++i) if (pool[i].check==check && pool[i].size==size) place=i;
    if (place<0) {
        if (pool_count<POOL) {
            place=pool_count;
            if ((pool[place].data=materials_room(POOL_ROOM))!=NULL) ++pool_count; else place=-1;
        } else for (int tries=0;tries<POOL && place<0;++tries) { /* the oldest one that nobody got */
            if (!pool[pool_next].used) place=pool_next;
            pool_next=(pool_next+1)%POOL;
        }
        if (place>=0) {
            memcpy(pool[place].data,data,size);
            memcpy(pool[place].data-REQUEST_BYTES+REQUEST_SIZE,&size,4);
            pool[place].size=size; pool[place].check=check; pool[place].used=0;
            for (int i=0;i<standin_count;++i) standin_bind(i,data,size);
        }
    }
    pthread_mutex_unlock(&standin_lock);
}
static double size_ratio(uint32_t a, uint32_t b) { return a>b ? (double)a/(b ? b : 1) : (double)b/(a ? a : 1); }
/* Keeps a healthy model when it is a wrestler's and none of about its size is kept yet. */
static void standin_offer(uint64_t request, const unsigned char *data, uint32_t size) {
    static atomic_uint listed;
    char name[32];
    const int bones=wrestler_bones(data,size,name);
    const uint64_t key=request_key(request); const uint32_t group=request_group(request);
    if (atomic_fetch_add(&listed,1)<150)
        printf("2K23 model: key %016llx group %x, %u bytes, %d wrestler bones, %s\n",(unsigned long long)key,group,size,bones,name);
    if (!bones || size>STANDIN_MAX) return;
    pthread_mutex_lock(&standin_lock);
    standins_load();
    /* One of about this size from the last start that has no materials gives its place: this wrestler's come now. */
    int known=standin_bytes+size>STANDIN_ALL, place=standin_count;
    for (int i=0;i<standin_count && !known;++i) {
        if (size_ratio(standins[i].size,size)>=1.25) continue;
        if (standins[i].materials || standins[i].fresh) known=1;
        else place=i;
    }
    unsigned char *copy=known || place>=STANDINS ? NULL : runtime_low_map(size,3);
    if (copy) {
        memcpy(copy,data,size);
        /* The old data stays: a model of this start may have been made from it. */
        standins[place]=(Standin){.key=key,.group=group,.size=size,.data=copy,.fresh=1};
        standin_bytes+=size;
        if (place==standin_count) ++standin_count;
        printf("2K23 stand-in: %s kept, %u bytes, %d bones\n",name,size,bones);
        for (int i=0;i<pool_count;++i) standin_bind(place,pool[i].data,pool[i].size);
        if (!standins[place].materials) standin_save(place);
    }
    pthread_mutex_unlock(&standin_lock);
}
/* Lets the reader of a damaged model read a healthy one: 1 when there is one of a similar size. */
static int standin_use(uint64_t request) {
    const uint32_t size=request_size(request), group=request_group(request);
    pthread_mutex_lock(&standin_lock);
    standins_load();
    int best=-1; double best_ratio=0;
    for (int i=0;i<standin_count;++i) {
        const double sizes=size_ratio(standins[i].size,size);
        const double ratio=sizes*(standins[i].group==group ? 1 : 1.5)*(standins[i].materials ? 1 : 2);
        if (sizes<=2.5 && (best<0 || ratio<best_ratio)) { best=i; best_ratio=ratio; }
    }
    if (best>=0) {
        const Standin *s=&standins[best];
        swapped.request=request; swapped.size=size;
        memcpy(&swapped.data,(const void *)(uintptr_t)(request+REQUEST_DATA),8);
        memcpy((void *)(uintptr_t)(request+REQUEST_DATA),&s->data,8);
        memcpy((void *)(uintptr_t)(request+REQUEST_SIZE),&s->size,4);
        const uint64_t key=request_key(request);
        unsigned place=0;
        while (place<replaced_count && place<REPLACED && replaced[place].key!=key) ++place;
        if (place==REPLACED) place=replaced_count%REPLACED;
        if (place>=replaced_count || replaced[place].key!=key) ++replaced_count;
        replaced[place].key=key; replaced[place].standin=best;
    }
    pthread_mutex_unlock(&standin_lock);
    printf("2K23 stand-in: key %016llx group %x, %u bytes: %s\n",(unsigned long long)request_key(request),group,size,
           best>=0 ? "healthy model used instead" : "none of this size");
    fflush(stdout);
    return best>=0;
}
/* The stand-in of a model object, or -1. */
static int standin_of(uint64_t model) {
    if (!model) return -1;
    const uint64_t key=request_key(model+MODEL_KEY);
    int found=-1;
    pthread_mutex_lock(&standin_lock);
    for (unsigned i=0;i<replaced_count && i<REPLACED;++i) if (replaced[i].key==key) found=replaced[i].standin;
    pthread_mutex_unlock(&standin_lock);
    return found;
}
/* The parts of a model object, 0xf0 bytes each. */
static unsigned char *model_parts(uint64_t model, int *count) {
    uint64_t parts=0; int32_t number=0;
    if (model) {
        memcpy(&number,(const void *)(uintptr_t)(model+MODEL_PART_COUNT),4);
        memcpy(&parts,(const void *)(uintptr_t)(model+MODEL_PARTS),8);
    }
    *count=parts && number>0 && number<=PARTS_MAX ? number : 0;
    return (unsigned char *)(uintptr_t)parts;
}
static const char *part_name(const unsigned char *part) {
    const char *name; memcpy(&name,part+PART_NAME,8);
    return name ? name : "";
}
static int parts_known(const unsigned char *parts, int count, const unsigned char *data, uint32_t size) {
    int known=0;
    for (int i=0;i<count;++i) known+=has_name(data,size,part_name(parts+(size_t)i*PART_BYTES));
    return known;
}
/* Whether a model was made from a stand-in: its parts have no materials and one of the used stand-ins has all names. */
static int made_from_standin(uint64_t model) {
    int count, result=0; const unsigned char *parts=model_parts(model,&count);
    if (!count) return 0;
    if (standin_of(model)>=0) return 1;
    for (int i=0;i<count;++i) if (word(parts+(size_t)i*PART_BYTES+PART_MATERIALS)) return 0;
    pthread_mutex_lock(&standin_lock);
    for (unsigned i=0;i<replaced_count && i<REPLACED && !result;++i) {
        const Standin *s=&standins[replaced[i].standin]; uint32_t size=0;
        const unsigned char *text=model_chunk(s->data,s->size,FOURCC('T','E','X','T'),&size);
        result=text && parts_known(parts,count,text,size)==count;
    }
    pthread_mutex_unlock(&standin_lock);
    return result;
}
/* The names of the parts that were changed for the look-up of the materials; set back right behind it. */
static _Thread_local struct { unsigned char *part; uint64_t name; } renamed[PARTS_MAX];
static _Thread_local int renamed_count;
static void names_back(void) {
    while (renamed_count) { --renamed_count; memcpy(renamed[renamed_count].part+PART_NAME,&renamed[renamed_count].name,8); }
}
/* A request with healthy materials for a model, or 0. Parts that they do not know get those of a part that they
 * know: a part without materials is not drawn. */
static uint64_t other_materials(uint64_t model) {
    static atomic_uint times;
    int count, best_known=0, unknown=0; unsigned char *parts=model_parts(model,&count);
    const unsigned char *best=NULL; uint32_t best_size=0;
    if (!count) return 0;
    pthread_mutex_lock(&standin_lock);
    standins_load();
    for (int i=0;i<standin_count;++i) {
        if (!standins[i].materials) continue;
        const int known=parts_known(parts,count,standins[i].materials,standins[i].material_size);
        if (known>best_known) { best_known=known; best=standins[i].materials; best_size=standins[i].material_size; }
    }
    int from=-1;
    for (int i=0;i<pool_count;++i) {
        const int known=parts_known(parts,count,pool[i].data,pool[i].size);
        if (known>best_known) { best_known=known; best=pool[i].data; best_size=pool[i].size; from=i; }
    }
    if (from>=0) pool[from].used=1;
    /* None knows a part of him: then the materials of a stand-in, under a name that they and its model share. */
    uint64_t good=0;
    for (int i=0;i<standin_count && !best;++i) {
        const Standin *s=&standins[i]; uint32_t text_size=0;
        const unsigned char *text=s->materials ? model_chunk(s->data,s->size,FOURCC('T','E','X','T'),&text_size) : NULL;
        if (!text || text_size<8) continue;
        for (uint64_t at=4+(uint64_t)word(text)*4;at<text_size && !best;) {
            const char *entry=(const char *)text+at;
            const size_t length=strnlen(entry,(size_t)(text_size-at));
            if (at+length>=text_size) break;
            if (length>=3 && strncasecmp(entry,"J_",2) && has_name(s->materials,s->material_size,entry)) {
                best=s->materials; best_size=s->material_size; good=(uintptr_t)entry;
            }
            at+=length+1;
        }
    }
    pthread_mutex_unlock(&standin_lock);
    if (atomic_fetch_add(&times,1)<24) {
        printf("2K23 materials: model %016llx with %d parts: healthy ones know %d (%d kept, %u bytes):",
               (unsigned long long)request_key(model+MODEL_KEY),count,best_known,pool_count,best_size);
        for (int i=0;i<count && i<12;++i) printf(" %.40s",part_name(parts+(size_t)i*PART_BYTES));
        printf("\n"); fflush(stdout);
    }
    if (!best) return 0;
    for (int i=0;i<count && !good;++i)
        if (has_name(best,best_size,part_name(parts+(size_t)i*PART_BYTES))) memcpy(&good,parts+(size_t)i*PART_BYTES+PART_NAME,8);
    names_back();
    for (int i=0;i<count;++i) {
        unsigned char *part=parts+(size_t)i*PART_BYTES;
        if (has_name(best,best_size,part_name(part))) continue;
        renamed[renamed_count].part=part;
        memcpy(&renamed[renamed_count].name,part+PART_NAME,8);
        memcpy(part+PART_NAME,&good,8);
        ++renamed_count; ++unknown;
    }
    if (unknown) { printf("2K23 materials: %d parts get those of %.40s\n",unknown,(const char *)(uintptr_t)good); fflush(stdout); }
    return (uintptr_t)best-REQUEST_BYTES;
}
/* The closing letters are looked for at every fourth byte from 8 on, as the game does. */
static int has_end(uint64_t request) {
    uint64_t data; int32_t size;
    memcpy(&data,(const void *)(uintptr_t)(request+REQUEST_DATA),8);
    memcpy(&size,(const void *)(uintptr_t)(request+REQUEST_SIZE),4);
    if (!data) return 0;
    for (int32_t at=(size-4) & ~3;at>=8;at-=4) {
        uint32_t letters; memcpy(&letters,(const void *)(uintptr_t)(data+(uint32_t)at),4);
        if (letters==FOURCC('E','N','D','!')) return 1;
    }
    return 0;
}
static uint64_t reader_of(uint64_t request) {
    uint64_t type_info, reader;
    memcpy(&type_info,(const void *)(uintptr_t)(request+REQUEST_TYPE),8);
    memcpy(&reader,(const void *)(uintptr_t)(type_info+8),8);
    return reader;
}
static void result_hook(GuestRegs *regs);
static void call_reader(GuestRegs *regs, uint64_t request) {
    if (guest_cpu_ahead()) { /* a function calls another one only itself there: the call from here, and what follows it */
        regs->gpr[GUEST_RDI]=request;
        regs->gpr[GUEST_RAX]=guest_cpu_call(reader_of(request),1,&request);
        result_hook(regs);
        return;
    }
    const uint64_t back=(uintptr_t)image+READER_RETURN;
    regs->gpr[GUEST_RDI]=request;
    regs->gpr[GUEST_RSP]-=8;
    memcpy((void *)(uintptr_t)regs->gpr[GUEST_RSP],&back,8);
    regs->rip=reader_of(request);
}
static int is_model(uint64_t request) {
    uint64_t type_info; memcpy(&type_info,(const void *)(uintptr_t)(request+REQUEST_TYPE),8);
    return type_info && word((const unsigned char *)(uintptr_t)type_info)==FOURCC('M','D','L','!');
}
/* Behind the reader: a stand-in goes out of the request again, a model that failed gets one. */
static void result_hook(GuestRegs *regs) {
    const uint64_t request=regs->gpr[GUEST_R12];
    const int well=(regs->gpr[GUEST_RAX] & 0xff)!=0;
    if (swapped.request==request) {
        memcpy((void *)(uintptr_t)(request+REQUEST_DATA),&swapped.data,8);
        memcpy((void *)(uintptr_t)(request+REQUEST_SIZE),&swapped.size,4);
        swapped.request=0;
        if (!well) remember_failed(request);
    } else if (!well && is_model(request)) {
        if (standin_use(request)) { call_reader(regs,request); return; }
        remember_failed(request);
    }
    regs->rip=(uintptr_t)image+(well ? READER_WELL : READER_FAILED);
}
static void reader_hook(GuestRegs *regs) {
    const uint64_t request=regs->gpr[GUEST_R12];
    uint64_t data, type_info; uint32_t type, start=0;
    memcpy(&data,(const void *)(uintptr_t)(request+REQUEST_DATA),8);
    memcpy(&type_info,(const void *)(uintptr_t)(request+REQUEST_TYPE),8);
    memcpy(&type,(const void *)(uintptr_t)type_info,4);
    if (data) memcpy(&start,(const void *)(uintptr_t)data,4);
    const int noise=unpack_failed!=request && start!=type && is_noise((const unsigned char *)(uintptr_t)data,request_size(request));
    const char *why=unpack_failed==request ? "unpacking failed" : noise_type(type,noise) ? "only noise" :
                    lettered_type(type,start) && start!=type ? "wrong start" : NULL;
    unpack_failed=0;
    if (why) {
        note_skipped(type,why);
        if (type!=FOURCC('M','D','L','!') || !standin_use(request)) {
            if (type==FOURCC('M','T','L','s'))
                printf("2K23 materials: key %016llx group %x, %u bytes: damaged\n",(unsigned long long)request_key(request),
                       request_group(request),request_size(request));
            remember_failed(request);
            regs->rip=(uintptr_t)image+READER_FAILED;
            return;
        }
    } else if (type==FOURCC('M','D','L','!')) {
        standin_offer(request,(const unsigned char *)(uintptr_t)data,request_size(request));
    } else if (type==FOURCC('M','T','L','s') && has_end(request)) {
        pool_offer((const unsigned char *)(uintptr_t)data,request_size(request));
    }
    /* The memory of a failed request serves another one now (1: a used place, for the search). */
    _Atomic uint64_t *old=find_failed(request);
    if (old) atomic_store(old,1);
    call_reader(regs,request);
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
/* Start of a function (push rbp; mov rbp,rsp) that takes a resource in rsi. */
static void start_function(GuestRegs *regs, uint64_t function) {
    regs->gpr[GUEST_RSP]-=8;
    memcpy((void *)(uintptr_t)regs->gpr[GUEST_RSP],&regs->gpr[GUEST_RBP],8);
    regs->gpr[GUEST_RBP]=regs->gpr[GUEST_RSP];
    regs->rip=(uintptr_t)image+function+4;
}
static void note_without(const char *what) {
    static atomic_uint times;
    const unsigned count=atomic_fetch_add(&times,1)+1;
    if (count<=20 || count%100==0) { printf("2K23 damaged data: model without its %s, %u so far\n",what,count); fflush(stdout); }
}
static void set_materials_hook(GuestRegs *regs) {
    const uint64_t request=regs->gpr[GUEST_RSI], model=regs->gpr[GUEST_RDI];
    if (request && (find_failed(request) || !has_end(request))) {
        regs->gpr[GUEST_RSI]=other_materials(model);
        if (!regs->gpr[GUEST_RSI]) note_without("materials");
    } else if (made_from_standin(model)) {
        /* Materials of the damaged wrestler himself: they stay when they know the parts of the stand-in. */
        int count=0; const unsigned char *parts=model_parts(model,&count);
        uint64_t data=0;
        if (request) memcpy(&data,(const void *)(uintptr_t)(request+REQUEST_DATA),8);
        if (!data || !parts_known(parts,count,(const unsigned char *)(uintptr_t)data,request_size(request))) {
            const uint64_t other=other_materials(model);
            if (other) regs->gpr[GUEST_RSI]=other;
        }
    }
    start_function(regs,SET_MATERIALS);
}
static void set_second_hook(GuestRegs *regs) {
    names_back(); /* the game calls this right behind the function of the materials */
    if (regs->gpr[GUEST_RSI] && (find_failed(regs->gpr[GUEST_RSI]) || standin_of(regs->gpr[GUEST_RDI])>=0)) {
        note_without("second resource");
        regs->gpr[GUEST_RSI]=0;
    }
    start_function(regs,SET_SECOND);
}
static void bones_hook(GuestRegs *regs) {
    static const float identity[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    uint64_t table; int missing=0;
    memcpy(&table,(const void *)(uintptr_t)(regs->gpr[GUEST_RBX]+BONE_TABLE),8);
    for (int i=0;i<BONE_COUNT;++i) {
        uint64_t bone=0;
        if (table) memcpy(&bone,(const void *)(uintptr_t)(table+(uint64_t)i*8),8);
        missing+=!bone;
        memcpy((void *)(uintptr_t)(regs->gpr[GUEST_R14]+BONE_COPIES+(uint64_t)i*64),bone ? (const void *)(uintptr_t)bone : identity,64);
    }
    static atomic_uint times;
    if (missing && atomic_fetch_add(&times,1)<10) {
        printf("2K23 damaged data: wrestler without %d of %d bones\n",missing,BONE_COUNT);
        fflush(stdout);
    }
    regs->gpr[GUEST_RAX]=0;
    regs->rip=(uintptr_t)image+BONES_NEXT;
}
static void muscle_origin_hook(GuestRegs *regs) {
    unsigned char *const muscles=(unsigned char *)(uintptr_t)regs->gpr[GUEST_R15];
    float position[4]={0,0,0,1};
    const uint32_t hips=word(muscles+MUSCLE_BONES);
    uint64_t skeleton, matrices=0;
    memcpy(&skeleton,muscles+MUSCLE_SKELETON,8);
    if (skeleton) memcpy(&matrices,(const void *)(uintptr_t)(skeleton+SKELETON_MATRICES),8);
    if (matrices && hips!=0xffffffffu) memcpy(position,(const void *)(uintptr_t)(matrices+(uint64_t)hips*64+0x30),16);
    memcpy(muscles+MUSCLE_POSITION,position,16);
    regs->rip=(uintptr_t)image+MUSCLE_ORIGIN_NEXT;
}
static void muscle_move_hook(GuestRegs *regs) {
    if (word((const unsigned char *)(uintptr_t)regs->gpr[GUEST_R14]+MUSCLE_BONES)!=0xffffffffu) {
        /* mov rdi,r14; the garbage in rcx is replaced three instructions later */
        regs->gpr[GUEST_RDI]=regs->gpr[GUEST_R14];
        regs->rip=(uintptr_t)image+MUSCLE_MOVE+3;
        return;
    }
    static atomic_int noted;
    if (!atomic_exchange(&noted,1)) { printf("2K23 damaged data: muscles of a wrestler without bones left alone\n"); fflush(stdout); }
    /* The end of the function: pops of rbx, r12 to r15 and rbp in front of the frame, ret. */
    uint64_t saved[7];
    memcpy(saved,(const void *)(uintptr_t)(regs->gpr[GUEST_RBP]-0x28),sizeof(saved));
    regs->gpr[GUEST_RSP]=regs->gpr[GUEST_RBP]+16;
    regs->gpr[GUEST_RBX]=saved[0]; regs->gpr[GUEST_R12]=saved[1]; regs->gpr[GUEST_R13]=saved[2];
    regs->gpr[GUEST_R14]=saved[3]; regs->gpr[GUEST_R15]=saved[4]; regs->gpr[GUEST_RBP]=saved[5];
    regs->rip=saved[6];
}
static int same(uint64_t offset, const unsigned char *bytes, size_t size) {
    return offset+size<=code_size && !memcmp(image+offset,bytes,size);
}
/* A video of the game that does not open. The videos on the screens of the arena (Movies/titantron/...) and in the menus have a list
 * of states; in state 2 the game waits for "open" and then takes the size of the picture out of the handle at VIDEO_HANDLE, without
 * asking whether there is one: with a damaged video the entrance ended there (27 December, three times at 0x2dc6eef). Such a video is
 * opened once more under the name of one from the same folder that did open, in this session or an earlier one (<user dir>/video.txt).
 * Without one, or when that fails too, it counts as played to its end: the game asks for exactly that state itself (0x2dc644d).
 *   0x2dc6e6e: cmp eax,3; jne VIDEO_WAIT; VIDEO_OPENED: mov eax,[rbx+VIDEO_ORDER]; mov [rbx+VIDEO_ORDER],0
 * rbx is the video, rsi its state in the list; the thread of the videos does what stands in VIDEO_ORDER when VIDEO_STEP is 1, and puts
 * 3 there when it is done. */
enum { VIDEO_OPENED=0x2dc6e77, VIDEO_WAIT=0x2dc6f33, VIDEO_EVENT=0x2dc6f35,
    VIDEO_HANDLE=0x10, VIDEO_ORDER=0x48, VIDEO_STEP=0x4c, VIDEO_GONE_ON=0x58, VIDEO_NAME=0x78, VIDEO_NAME_SIZE=128, VIDEO_PLAYED=10 };
static const unsigned char video_opened_bytes[]={0x83,0xf8,0x03,0x0f,0x85,0xbc,0,0,0, 0x8b,0x43,0x48, 0xc7,0x43,0x48,0,0,0,0};
static const unsigned char video_wait_bytes[]={0x31,0xc0,0x48,0x83,0xc4,0x08};
static char video_well[VIDEO_NAME_SIZE]; /* the last one of the arena's screens that opened */
static int video_known;
static int arena_video(const char *name) {
    static const char folder[]="movies/titantron/";
    for (int i=0;folder[i];++i) if ((name[i]|0x20)!=(folder[i]|0x20)) return 0;
    return 1;
}
static void video_file(char *path, size_t size) { snprintf(path,size,"%s/video.txt",runtime_file_user_dir()); }
static void video_load(void) {
    if (video_known++) return;
    char path[1024], name[VIDEO_NAME_SIZE]; video_file(path,sizeof(path));
    FILE *f=fopen(path,"r");
    if (!f) return;
    if (fgets(name,sizeof(name),f)) {
        name[strcspn(name,"\r\n")]=0;
        if (arena_video(name)) snprintf(video_well,sizeof(video_well),"%s",name);
    }
    fclose(f);
}
static void video_opened(const char *name) {
    video_load();
    if (!arena_video(name) || !strcmp(video_well,name)) return;
    const int first=!*video_well;
    snprintf(video_well,sizeof(video_well),"%s",name);
    char path[1024]; video_file(path,sizeof(path));
    FILE *f=first ? fopen(path,"w") : NULL; /* one is enough for the next start */
    if (f) { fprintf(f,"%s\n",name); fclose(f); }
}
static void video_hook(GuestRegs *regs) {
    unsigned char *const video=(unsigned char *)(uintptr_t)regs->gpr[GUEST_RBX];
    uint64_t handle; char name[VIDEO_NAME_SIZE];
    memcpy(&handle,video+VIDEO_HANDLE,8);
    memcpy(name,video+VIDEO_NAME,sizeof(name)); name[sizeof(name)-1]=0;
    if (handle) {
        video_opened(name);
        regs->gpr[GUEST_RAX]=word(video+VIDEO_ORDER); /* what stood here */
        regs->rip=(uintptr_t)image+VIDEO_OPENED+3;
        return;
    }
    static unsigned times;
    const int other=(video_load(),arena_video(name)) && *video_well && strcmp(video_well,name);
    if (++times<=30) {
        printf("2K23 damaged data: video \"%s\" does not open, %s%s%s (order %u, %u so far)\n",name,other ? "\"" : "",
               other ? video_well : "counts as played",other ? "\" instead" : "",word(video+VIDEO_ORDER),times);
        fflush(stdout);
    }
    const uint32_t none=0, played=VIDEO_PLAYED;
    memcpy(video+VIDEO_GONE_ON,&none,4);
    if (other) {
        memset(video+VIDEO_NAME,0,VIDEO_NAME_SIZE);
        memcpy(video+VIDEO_NAME,video_well,strlen(video_well));
        __atomic_store_n((uint32_t *)(void *)(video+VIDEO_STEP),1u,__ATOMIC_SEQ_CST); /* last: the other thread starts with it */
        regs->rip=(uintptr_t)image+VIDEO_WAIT;
        return;
    }
    runtime_allow_null(); /* what else looks at this video finds zeros */
    memcpy(video+VIDEO_ORDER,&none,4); memcpy(video+VIDEO_STEP,&none,4);
    memcpy((void *)(uintptr_t)regs->gpr[GUEST_RSI],&played,4);
    regs->gpr[GUEST_RAX]=1;
    regs->rip=(uintptr_t)image+VIDEO_EVENT;
}
/* The size of the picture the game draws, 1920x1080 on a PS4 and 3200x1800 on a PS4 Pro with a 4K screen (it stretches
 * that to the screen itself, with the menus on top). A phone spends 50 ms on one 1920x1080 picture of a match, so the
 * setting "Rendering resolution" (GOW3_GAME_RES=<width>x<height>) goes in here:
 *   mov eax,3200; mov ecx,1920; mov edx,1080; lea rsi,[rbp-0x90]; cmovae ecx,eax; mov eax,1800; cmovae edx,eax;
 *   mov [width],ecx; mov [height],edx */
enum { SIZE_CODE=0x1b3077e };
static const unsigned char size_bytes[]={0xb8,0x80,0x0c,0,0, 0xb9,0x80,0x07,0,0, 0xba,0x38,0x04,0,0,
    0x48,0x8d,0xb5,0x70,0xff,0xff,0xff, 0x0f,0x43,0xc8, 0xb8,0x08,0x07,0,0, 0x0f,0x43,0xd0, 0x89,0x0d};
static uint32_t picture_width, picture_height;
/* What stands in the state file: the size a start was tried with, until that start has run for a while. */
static void note_size(const char *word) {
    const char *path=getenv("GOW3_SIZE_STATE");
    if (!path || !*path) return;
    if (!word) { remove(path); return; }
    FILE *f=fopen(path,"w");
    if (f) { fprintf(f,"%s\n",word); fclose(f); }
}
static int size_failed(const char *wanted) {
    const char *path=getenv("GOW3_SIZE_STATE");
    char word[32]="";
    FILE *f=path && *path ? fopen(path,"r") : NULL;
    if (f) { if (!fgets(word,sizeof(word),f)) *word=0; fclose(f); }
    word[strcspn(word,"\n")]=0;
    return *word && !strcmp(word,wanted);
}
/* The game makes a list of the sizes it may draw at (SIZES, two numbers each, and how many: SIZE_COUNT) and takes one of them at
 * the start of every picture. With 848x480 the list was empty and the game read its place -1 (crash of 2026-12-26). The sizes of
 * the settings are now exactly 16:9 and 64 wide a step, as 960x540 is; should the list be empty still, our size goes in. */
enum { SIZES=0x50292c8, SIZE_COUNT=0x50292dc, TAKE_SIZE=0x2c9c592, CHANGE_SIZE=0x2c9ccf4 };
static const unsigned char take_size_bytes[]={0x41,0x8b,0x9e,0x94,0x22,0,0, 0x85,0xdb, 0x78,0x0e}; /* mov ebx,[r14+0x2294]; test; js */
static const unsigned char change_size_bytes[]={0x8b,0x0d,0xe2,0xc5,0x38,0x02, 0x8d,0x41,0xff};     /* mov ecx,[count]; lea eax,[rcx-1] */
static void check_sizes(void) {
    static atomic_int seen;
    if (atomic_load(&seen)) return;
    int32_t count; uint64_t list;
    memcpy(&count,image+SIZE_COUNT,4); memcpy(&list,image+SIZES,8);
    if (!list || atomic_exchange(&seen,1)) return;
    printf("2K23 picture: %d sizes in the list of the game:",count);
    for (int i=0;i<count && i<12;++i) printf(" %ux%u",word((const unsigned char *)(uintptr_t)list+i*8),word((const unsigned char *)(uintptr_t)list+i*8+4));
    if (count<=0 && picture_width) {
        const uint32_t size[2]={picture_width,picture_height}; const int32_t one=1;
        memcpy((void *)(uintptr_t)list,size,8);
        memcpy(image+SIZE_COUNT,&one,4);
        printf(" none, %ux%u goes in",size[0],size[1]);
    }
    printf("\n"); fflush(stdout);
}
static void take_size_hook(GuestRegs *regs) {
    check_sizes();
    regs->gpr[GUEST_RBX]=word((const unsigned char *)(uintptr_t)regs->gpr[GUEST_R14]+0x2294);
    regs->rip=(uintptr_t)image+TAKE_SIZE+7;
}
static void change_size_hook(GuestRegs *regs) {
    check_sizes();
    regs->gpr[GUEST_RCX]=word(image+SIZE_COUNT);
    regs->rip=(uintptr_t)image+CHANGE_SIZE+6;
}
/* Translated ahead of time, the numbers cannot be changed in the code: they go into the registers in front of the place that stores them. */
enum { SIZE_STORE=SIZE_CODE+33 }; /* mov [width],ecx */
static void store_size_hook(GuestRegs *regs) {
    regs->gpr[GUEST_RCX]=picture_width;
    regs->gpr[GUEST_RDX]=picture_height;
}
static void set_picture_size(const char *wanted) {
    unsigned width=0, height=0;
    if (wanted && *wanted && strcmp(wanted,"960x540")) {
        if (size_failed(wanted)) {
            printf("2K23 picture: the last start with %s ended at once, 960x540 this time\n",wanted);
            note_size(NULL);
            wanted="960x540";
        } else note_size(wanted);
    }
    if (!wanted || !*wanted) return;
    if (sscanf(wanted,"%ux%u",&width,&height)!=2 || width<640 || height<360 || width>3840 || height>2160 || width%2 || height%2) {
        printf("2K23 picture: \"%s\" is no size, the game keeps its own\n",wanted);
        return;
    }
    const unsigned char *code=same(SIZE_CODE,size_bytes,sizeof(size_bytes)) ? image+SIZE_CODE : NULL;
#ifndef _WIN32
    if (!code) code=memmem(image,code_size,size_bytes,sizeof(size_bytes));
#endif
    if (!code) {
        printf("2K23 picture: another version of the game, it keeps its own size\n");
        return;
    }
    unsigned char bytes[sizeof(size_bytes)];
    memcpy(bytes,size_bytes,sizeof(bytes));
    const uint32_t w=width, h=height;
    picture_width=w; picture_height=h;
    memcpy(bytes+1,&w,4); memcpy(bytes+6,&w,4); memcpy(bytes+11,&h,4); memcpy(bytes+26,&h,4);
    const int set=guest_cpu_ahead() ? code==image+SIZE_CODE && guest_cpu_hook((uintptr_t)image+SIZE_STORE,6,store_size_hook)
                                    : guest_cpu_patch((uintptr_t)code,bytes,sizeof(bytes));
    printf("2K23 picture: %ux%u %s at 0x%llx\n",width,height,set ? "set" : "could not be set",
           (unsigned long long)(code-image));
    printf("2K23 picture: list of sizes %s\n",same(TAKE_SIZE,take_size_bytes,sizeof(take_size_bytes)) && same(CHANGE_SIZE,change_size_bytes,sizeof(change_size_bytes)) &&
           guest_cpu_hook((uintptr_t)image+TAKE_SIZE,7,take_size_hook) && guest_cpu_hook((uintptr_t)image+CHANGE_SIZE,6,change_size_hook) ? "watched" : "not watched");
}
/* The clock of the game. The main loop at 0xab2932 runs once for every picture and measures how long the last one took (at most
 * 1/6 s), but little of the game uses that time: 1025 places use the frame rate the game has chosen. Timers are "seconds times
 * frame rate" and lose 1 with every picture (0xdbc00c), others gain "steps of 1/60 s per picture" (0x10b8330), the physics
 * (0x2d3d6d0), the ropes (0x14011b3) and cloth and hair (0x2b8a3c4) take one step per picture. The game chooses 60 for menus and
 * matches and 30 for its scenes; at 28 pictures per second everything in a match ran at half speed.
 *
 * It can also run whole matches at 30: with the switch RATE_LOCK the 40 places that would choose 60 choose 30 (0xdf3375). All
 * numbers have to change together, as the game does it there (set_rate): the frame rate as a number and a float, the length of a
 * picture in seconds and milliseconds, the steps per picture and their inverse. With only some of them the loading of a match
 * never ended (build of 2026-12-25, 16:05).
 *
 * Plans (choose_plan):
 *   ALWAYS_30: the frame rate limit of the settings is 30 (up to 54: the game knows nothing between 30 and 60): 30 from the start,
 *              as on a console with the switch on. In menus and while loading the game may choose 60 again and keeps it, in a
 *              match it gets 30.
 *   MATCH_30:  more are wanted, or loading did not work with 30: 30 only while a match is drawn, and with a higher limit only
 *              when the phone does not reach it.
 * When nothing is loaded for a while without a match, ALWAYS_30 lets go for a few seconds: if the loading goes on then, the plan is
 * MATCH_30 from there on, also at the next start (GOW3_RATE_STATE).
 *
 * In a match the step in seconds is the time that has really passed, in whole 1/60 s: 2 at 30 pictures per second, 2 or 3 in turns
 * at 25. Not more than MOST_STEPS, below 20 it gets slower: longer steps are not safe for the physics. About 420 places ask for the
 * steps per picture with the same few instructions (0xe8d7da): FREE_TICKS if it is above 0 and the byte at 0x511b414 is 0, else TICKS.
 * The game leaves FREE_TICKS at 0; in a match the real steps stand there, so that what counts with them keeps its speed too when the
 * phone does not reach 30.
 * The pictures do not start as evenly as they are shown (17 and 50 ms in turns look like 33 and 33), so the steps follow the middle
 * of the last pictures and not every single one: else everything moves now too fast and now too slow.
 * The ropes have a thread of their own that gets a number of steps of 1/60 s, 1 at 60 pictures per second and 2 at 30 (0x14011d3). It
 * gets as many as the match takes (rope_count_hook), in portions of 1 and 2 as the game knows them: with 2 of 3 they swung on slowly
 * while the wrestlers had long moved away.
 * Cloth and the renderer read copies of ours (OUR_...), in the unused end of the last page of the game's data: cloth
 * never takes a longer step than 1/30 s, the renderer works as at 60 while a match is drawn, also in its scenes (when it knew of 30, a
 * picture took an Adreno 725 34 to 37 ms, in earlier matches 28 to 33), and the picture output never waits for a second refresh of
 * the screen itself: the port spaces the pictures (gow3gpu_cap_frame_rate).
 * GOW3_REAL_TIME=0 leaves the game alone. */
enum { LOOP=0xab295c, LOOP_NEXT=0xab2963, LOOP_VALUE=0x42f8040, LOCK_CHECK=0xdf3375,
    RATE_NUMBER=0x511b3d8, RATE_LOCK=0x511b3dc, STEP_VALUE=0x511b3e0, RATE_FLOAT=0x511b3e4, RATE_MS=0x511b3e8, RATE_WHOLE_MS=0x511b3ec,
    TICKS=0x511b400, PER_TICK=0x511b404, RATE_LIMIT=0x511b408, FREE_TICKS=0x511b40c,
    SCENE=0x503ca10, SCENE_KIND=0x878, /* 1: a scene of the game, 2: play */
    CONST_1=0x31d7404, CONST_HALF=0x31d7408, CONST_2=0x31d8374, CONST_60TH=0x31e2720, CONST_30TH=0x32269e0,
    ROPE_NEXT=0x1401170, ROPE_OBJECT=0x140117a, ROPE_DONE=0x1401100, ROPE_COUNT=0x14011b3, ROPE_COUNT_NEXT=0x14011b9,
    DATA_END=0x511ef30, OUR_NUMBER=0x511ef80, OUR_RATE=0x511ef84, OUR_RENDER=0x511ef88, OUR_OUTPUT=0x511ef8c, CODE_END=0x31d6000, MOST_STEPS=3, MATCH_DRAWS=320 };
static const unsigned char loop_bytes[]={0x48,0x8b,0x05,0xdd,0x56,0x84,0x03, 0xff,0x05,0x1f,0xe2,0x45,0x03}; /* mov rax,[..]; inc [..] */
static const unsigned char lock_bytes[]={0x83,0x3d,0x60,0x80,0x32,0x04,0x00, 0x74,0x37};                    /* cmp [lock],0; je 60 */
/* How many steps of the game this picture stands for. `behind` is what is left over, for the next one, `pace` the steps that the last
 * pictures took on average: only the two whole numbers around it are used, while not much is left over. */
unsigned runtime_wwe2k23_steps(double passed, double step, double *behind, double *pace) {
    if (!(passed>=0) || passed>0.25) { *behind=0; *pace=0; return 1; } /* loading, or back from the menu of the phone */
    const double due=*behind+passed;
    double steps=(double)(long)(due/step+0.5);
    if (*pace<=0) *pace=passed/step;
    *pace+=(passed/step-*pace)*0.1;
    if (*behind>=-1.25*step && *behind<=0.95*step) {
        const double low=(double)(long)(*pace+0.1), high=(double)(long)(*pace+0.9); /* 1.9 to 2.1: always 2 */
        if (steps<low) steps=low;
        if (steps>high) steps=high;
    }
    if (steps<1) steps=1;
    if (steps>MOST_STEPS) steps=MOST_STEPS;
    *behind=due-steps*step;
    if (*behind>step) *behind=step;
    if (*behind<-1.5*step) *behind=-1.5*step;
    return (unsigned)steps;
}
/* Where the clock is in the versions of the game that are known. 01.22 (with the update): read out of the code that the logs of
 * 27 December hold. The main loop there adds 1 to its count and loads the step like 01.00, the ropes compare the frame rate with 30 and
 * 25, the cloth (0x2bf77d8) loads the steps and the rate; all their numbers are 0x2178a0 behind those of 01.00. What lies between them
 * was not seen in use, so it is looked at before anything is changed (numbers_fit). */
typedef struct {
    const char *version;
    uint32_t loop, loop_next, loop_value;
    uint32_t rate_number, rate_lock, step_value, rate_float, rate_ms, rate_whole_ms, ticks, per_tick, rate_limit, free_ticks;
    uint32_t rope_next, rope_object, rope_done, rope_count, rope_count_next, numbers, numbers_end, code_end;
    int first; /* 01.00: all other fixes too */
    uint32_t our_number, our_rate, our_render, our_output, data_end; /* copies of ours for cloth and renderer */
} ClockPlaces;
enum { MOVED_122=0x2178a0 };
static const ClockPlaces clock_122={"01.22",0xace5d3,0xace5da,0x4505210,
    RATE_NUMBER+MOVED_122,RATE_LOCK+MOVED_122,STEP_VALUE+MOVED_122,RATE_FLOAT+MOVED_122,RATE_MS+MOVED_122,RATE_WHOLE_MS+MOVED_122,
    TICKS+MOVED_122,PER_TICK+MOVED_122,RATE_LIMIT+MOVED_122,FREE_TICKS+MOVED_122,
    0x1432ea0,0x1432eae,0x1432e20,0x1432ee7,0x1432eed,0x5332c70,0x5332cc0,0x3260000,0,
    0x5336d80,0x5336d84,0x5336d88,0x5336d8c,0x5336d38};
static ClockPlaces spot={"01.00",LOOP,LOOP_NEXT,LOOP_VALUE,
    RATE_NUMBER,RATE_LOCK,STEP_VALUE,RATE_FLOAT,RATE_MS,RATE_WHOLE_MS,TICKS,PER_TICK,RATE_LIMIT,FREE_TICKS,
    ROPE_NEXT,ROPE_OBJECT,ROPE_DONE,ROPE_COUNT,ROPE_COUNT_NEXT,0x511b3d0,0x511b41c,CODE_END,1,
    OUR_NUMBER,OUR_RATE,OUR_RENDER,OUR_OUTPUT,DATA_END};
static int ours_known; /* cloth and renderer read our copies */
static atomic_uint loops, loop_steps, steps_seen[MOST_STEPS+1], rope_steps /* of this picture, 0: as the game says */;
static int numbers_known; /* the numbers of the clock are what they should be */
static float float_at(uint64_t offset) { float v; memcpy(&v,image+offset,4); return v; }
static int int_at(uint64_t offset) { int v; memcpy(&v,image+offset,4); return v; }
static void set_float(uint64_t offset, float v) { memcpy(image+offset,&v,4); }
static void set_int(uint64_t offset, int v) { memcpy(image+offset,&v,4); }
static int near_to(double a, double b) { return a-b<b*0.02 && b-a<b*0.02; }
/* 60 or 30, all numbers as the game sets them at 0xdf337e. */
static float own_step; /* the length of a picture as the game has it; in a match another one stands in its place */
static void set_rate(int number) {
    const int is_30=number==30;
    const float rate=(float)number;
    set_int(spot.rate_number,number); set_float(spot.rate_float,rate);
    set_float(spot.ticks,is_30 ? 2 : 1); set_float(spot.per_tick,is_30 ? 0.5F : 1);
    own_step=spot.first ? float_at(is_30 ? CONST_30TH : CONST_60TH) : is_30 ? 1/30.0F : 1/60.0F; set_float(spot.step_value,own_step);
    set_int(spot.rate_limit,is_30 ? 30 : 0);
    set_float(spot.rate_ms,1000/rate); set_int(spot.rate_whole_ms,1000/number);
}
static int rate_code_known(void) {
    return same(LOCK_CHECK,lock_bytes,sizeof(lock_bytes)) && near_to((double)float_at(CONST_1),1) && near_to((double)float_at(CONST_HALF),0.5) &&
        near_to((double)float_at(CONST_2),2) && near_to((double)float_at(CONST_60TH),1/60.0) && near_to((double)float_at(CONST_30TH),1/30.0);
}
/* 01.22: do the numbers belong together as set_rate leaves them? The game sets them itself, some time after its start. */
static int numbers_fit(void) {
    const int number=int_at(spot.rate_number), lock=int_at(spot.rate_lock), limit=int_at(spot.rate_limit);
    const double number_f=number;
    return (number==60 || number==30) && (lock==0 || lock==1) && (limit==0 || limit==30) && near_to((double)float_at(spot.step_value)*number_f,1) &&
        near_to((double)float_at(spot.rate_float),number_f) && near_to((double)float_at(spot.rate_ms)*number_f,1000) &&
        int_at(spot.rate_whole_ms)==1000/number && near_to((double)float_at(spot.ticks)*number_f,60) && near_to((double)float_at(spot.per_tick)*60,number_f) &&
        int_at(spot.free_ticks)==0;
}
static void print_numbers(const char *what) {
    printf("2K23 numbers: %s:",what);
    for (uint32_t place=spot.numbers;place<spot.numbers_end;place+=4) printf(" %x",(unsigned)int_at(place));
    printf("\n"); fflush(stdout);
}
/* What stands in the state file: "fine" (a match was loaded with 30 from the start) or "stuck". */
static int stuck_before(void) {
    const char *path=getenv("GOW3_RATE_STATE");
    char word[16]="";
    FILE *f=path && *path ? fopen(path,"r") : NULL;
    if (f) { if (!fgets(word,sizeof(word),f)) *word=0; fclose(f); }
    return !strncmp(word,"stuck",5) ? 1 : !strncmp(word,"fine",4) ? -1 : 0;
}
static void note_loading(const char *word) {
    const char *path=getenv("GOW3_RATE_STATE");
    FILE *f=path && *path ? fopen(path,"w") : NULL;
    if (f) { fprintf(f,"%s\n",word); fclose(f); }
}
enum { NO_PLAN, GAME_RATE, MATCH_30, ALWAYS_30 };
static const char *const plan_names[]={"none","the game decides","30 in matches","30 always"};
static struct {
    int plan, started, proven;  /* started: 30 was set once; proven: a match was loaded with ALWAYS_30 */
    int is_match, ours;         /* a match is drawn; 30 stands there because of us */
    double start, match_since, menu_since, slow_since;
    double looked, window, quiet_since, let_go, waited; uint64_t bytes, let_go_bytes; int tries; unsigned presses; /* a loading that does not go on */
    int too_slow;               /* the phone did not reach a higher limit in a match */
    int seen, changes, capped;
} rate_state;
static void say_rate(double now, const char *what) {
    if (rate_state.changes++<60)
        printf("2K23 rate: %s after %.0f s (%s, frame rate %d, limit %u)\n",what,now-rate_state.start,rate_state.is_match ? "a match" : "no match",
               int_at(spot.rate_number),gow3gpu_frame_limit());
}
/* Is a match drawn? Looked at twice a second; on after two looks, off after one. */
static int match_drawn(double now) {
    static double since; static uint64_t draws_before; static unsigned pictures, heavy;
    ++pictures;
    if (now-since<0.5) return rate_state.is_match;
    const uint64_t draws=gow3gpu_draw_count();
    heavy=draws-draws_before>=(uint64_t)MATCH_DRAWS*pictures ? heavy+1 : 0;
    since=now; draws_before=draws; pictures=0;
    if ((heavy>=2)!=rate_state.is_match) {
        rate_state.is_match=heavy>=2;
        if (rate_state.is_match) rate_state.match_since=now; else rate_state.menu_since=now;
    }
    return rate_state.is_match;
}
static void take_30(void) { set_int(spot.rate_lock,1); set_rate(30); rate_state.ours=1; }
static void give_back(void) { set_int(spot.rate_lock,0); if (int_at(spot.rate_number)==30) set_rate(60); rate_state.ours=0; }
/* ALWAYS_30 without a match: is this a loading that waits for 60? When little was read for a while, let go for 4 s and see. In a
 * menu nothing happens then, unless somebody goes on just now: that tells nothing for the next start. */
static double patience(void) { return rate_state.proven ? 45 : 20; }
static void watch_loading(double now) {
    enum { MOST_TRIES=4, WINDOW=5 }; /* music goes on: that is less than 1 MiB in five seconds */
    if (now-rate_state.looked<0.5) return;
    rate_state.looked=now;
    uint64_t count, bytes; runtime_file_totals(&count,&bytes);
    if (rate_state.let_go>0) {
        if (bytes-rate_state.let_go_bytes>=2u<<20) {
            const int pressed=runtime_pad_press_count()!=rate_state.presses;
            rate_state.plan=MATCH_30; rate_state.let_go=0;
            if (pressed) note_loading("");
            say_rate(now,pressed ? "somebody went on, from now on 30 only in matches" : "the loading went on with 60, from now on 30 only in matches");
        } else if (now-rate_state.let_go>4) {
            rate_state.let_go=0; rate_state.quiet_since=now; rate_state.waited*=2;
            take_30();
            say_rate(now,"nothing was waiting for 60, 30 again");
        }
        return;
    }
    if (bytes-rate_state.bytes>=1u<<20) { rate_state.quiet_since=now; rate_state.tries=0; rate_state.waited=patience(); }
    if (now-rate_state.window>=WINDOW || rate_state.quiet_since==now) { rate_state.window=now; rate_state.bytes=bytes; }
    if (int_at(spot.rate_number)!=30 || bytes<(uint64_t)400<<20 || now-rate_state.quiet_since<rate_state.waited || rate_state.tries>=MOST_TRIES) return;
    ++rate_state.tries; rate_state.let_go=now; rate_state.let_go_bytes=bytes; rate_state.presses=runtime_pad_press_count(); rate_state.proven=0;
    note_loading("stuck"); /* until a match shows that it is not */
    give_back();
    say_rate(now,"nothing loaded for a while, 60 for a moment");
}
static void follow_plan(double now, int slow) {
    const unsigned limit=gow3gpu_frame_limit();
    const int low_limit=limit && limit<55;
    if (!rate_state.plan) { /* the first picture */
        const int before=stuck_before();
        rate_state.start=rate_state.window=rate_state.quiet_since=rate_state.menu_since=now;
        rate_state.proven=before<0; rate_state.waited=patience();
        rate_state.plan=low_limit && before<=0 ? ALWAYS_30 : MATCH_30;
        printf("2K23 rate: plan \"%s\"%s\n",plan_names[rate_state.plan],before>0 ? " (the loading was stuck with 30 before)" : "");
    }
    int number=int_at(spot.rate_number);
    if (rate_state.plan==ALWAYS_30 && !rate_state.started && number==60) { /* once; what the game chooses later in a menu stays */
        rate_state.started=1;
        take_30(); number=rate_state.seen=30;
        say_rate(now,"30 from the start");
    }
    if (rate_state.seen && number!=rate_state.seen) say_rate(now,"the game chose another frame rate");
    if (rate_state.plan==ALWAYS_30 && !low_limit) { /* changed in the menu of the port */
        rate_state.plan=MATCH_30; rate_state.let_go=0;
        say_rate(now,"a higher limit, from now on 30 only in matches");
    }
    if (rate_state.is_match) {
        rate_state.let_go=0;
        rate_state.quiet_since=rate_state.window=now;
        if (rate_state.plan==ALWAYS_30 && !rate_state.proven) { rate_state.proven=1; note_loading("fine"); say_rate(now,"a match was loaded with 30"); }
        if (!slow) rate_state.slow_since=now;
        if (now-rate_state.slow_since>4) rate_state.too_slow=1; /* so long the phone gets to reach a higher limit */
        if (number==60 && (low_limit || rate_state.ours || rate_state.too_slow)) { take_30(); say_rate(now,"30 for this match"); }
    } else {
        rate_state.slow_since=now;
        if (rate_state.plan==MATCH_30 && rate_state.ours && now-rate_state.menu_since>2) { give_back(); say_rate(now,"60 again"); }
        if (rate_state.plan==ALWAYS_30) watch_loading(now);
    }
    if (rate_state.plan==ALWAYS_30 && !(rate_state.let_go>0) && !int_at(spot.rate_lock)) set_int(spot.rate_lock,1);
    number=int_at(spot.rate_number);
    rate_state.seen=number;
    const int cap=number==30 || number==25 ? number : 0; /* faster pictures would speed the game up */
    if (cap!=rate_state.capped) { rate_state.capped=cap; gow3gpu_cap_frame_rate((unsigned)cap); }
}
static void next_picture(double now) {
    static double last, behind, pace, average=1/60.0;
    static float written, written_ticks; /* the step that stands there */
    static int slow;
    const double passed=now-last;
    last=now;
    if (passed>0 && passed<0.25) average+=(passed-average)*0.05;
    slow=average>(slow ? 1/52.0 : 1/43.0);
    const int match=match_drawn(now);
    float step=float_at(spot.step_value);
    if (memcmp(&step,&written,4)) own_step=step; /* the game has set it */
    if (rate_state.plan!=GAME_RATE) follow_plan(now,slow);
    step=own_step;
    const int number=int_at(spot.rate_number);
    const float rate=float_at(spot.rate_float);
    int our_number=number, our_render=number;
    float our_rate=rate, ticks=0;
    unsigned steps=1;
    if (match && number>=24 && number<=60 && near_to((double)own_step*number,1)) {
        steps=runtime_wwe2k23_steps(passed,1/60.0,&behind,&pace);
        ticks=(float)steps;
        if (steps>1 || number<60) {
            step=(float)steps/60;
            uint32_t bits; memcpy(&bits,&step,4); ++bits; memcpy(&step,&bits,4); /* a hair more: never the same as the game's own */
        }
        if (slow && number>30) our_number=30;
        if (near_to((double)rate,number)) our_rate=steps>1 ? 30 : 60; /* cloth: never a longer step than the game's own */
        if (!gow3gpu_renderer_at_30()) our_render=60;
        atomic_fetch_add(&steps_seen[steps],1);
    } else behind=pace=0;
    atomic_store(&rope_steps,(unsigned)ticks);
    set_float(spot.step_value,step);
    written=step;
    const float free_ticks=float_at(spot.free_ticks);
    if (!memcmp(&free_ticks,&written_ticks,4)) { set_float(spot.free_ticks,ticks); written_ticks=ticks; } /* else it is the game's */
    const int our_output=number==30 && rate_state.capped ? 60 : number;
    if (ours_known) {
        set_int(spot.our_number,our_number); set_float(spot.our_rate,our_rate); set_int(spot.our_render,our_render);
        set_int(spot.our_output,our_output);
    }
    atomic_fetch_add(&loops,1); atomic_fetch_add(&loop_steps,steps);
}
static void loop_hook(GuestRegs *regs) {
    uint64_t value;
    memcpy(&value,image+spot.loop_value,8);
    regs->gpr[GUEST_RAX]=value;
    regs->rip=(uintptr_t)image+spot.loop_next;
    if (!numbers_known) { /* only 01.22 comes here */
        enum { MOST_LOOKS=3000 };
        static int looks;
        if (looks<MOST_LOOKS) ++looks;
        numbers_known=numbers_fit();
        if (ours_known && !numbers_known) { /* cloth and renderer read them already */
            set_int(spot.our_number,int_at(spot.rate_number)); set_int(spot.our_rate,int_at(spot.rate_float));
            set_int(spot.our_render,int_at(spot.rate_number)); set_int(spot.our_output,int_at(spot.rate_number));
        }
        if (numbers_known) print_numbers("they fit, the clock of this version is known");
        else {
            static int told;
            if (told<looks && (looks==1 || looks==300 || looks==MOST_LOOKS)) print_numbers((told=looks)<MOST_LOOKS ? "not set yet" : "they do not fit, the game keeps its own clock");
            return;
        }
    }
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC,&time);
    next_picture((double)time.tv_sec+(double)time.tv_nsec/1e9);
}
/* The thread of the ropes: for every object with ropes it puts the steps, 1 or 2, into its frame, starts the three ropes with them and
 * waits for them. Here it does that again until all steps of the picture are done. */
static unsigned rope_left; /* only this thread */
static uint64_t rope_portion(void) { /* what the game compares with 30 and 25 */
    if (rope_left>=2) { rope_left-=2; return 30; }
    rope_left=0;
    return 60;
}
static void rope_count_hook(GuestRegs *regs) {
    const int number=int_at(spot.rate_number);
    const unsigned steps=atomic_load(&rope_steps);
    rope_left=steps ? steps : number==30 || number==25 ? 2 : 1;
    regs->gpr[GUEST_RAX]=rope_portion();
    regs->rip=(uintptr_t)image+spot.rope_count_next;
}
static void rope_next_hook(GuestRegs *regs) {
    if (rope_left) {
        regs->gpr[GUEST_RAX]=rope_portion();
        regs->rip=(uintptr_t)image+ROPE_COUNT_NEXT;
        return;
    }
    regs->gpr[GUEST_R14]+=8; regs->gpr[GUEST_R12]-=8;
    if (regs->gpr[GUEST_R12]) regs->rip=(uintptr_t)image+ROPE_OBJECT; else regs->rip=(uintptr_t)image+ROPE_DONE;
}
/* 01.22: the object is in another register, and the way out is longer. */
static void rope_next_hook_122(GuestRegs *regs) {
    if (rope_left) {
        regs->gpr[GUEST_RAX]=rope_portion();
        regs->rip=(uintptr_t)image+spot.rope_count_next;
        return;
    }
    regs->gpr[GUEST_R15]+=8; regs->gpr[GUEST_R12]-=8;
    regs->rip=(uintptr_t)image+(regs->gpr[GUEST_R12] ? spot.rope_object : spot.rope_done);
}
static int install_ropes_122(void) {
    static const unsigned char next[]={0x49,0x83,0xc7,0x08, 0x49,0x83,0xc4,0xf8, 0x0f,0x84,0x72,0xff,0xff,0xff}; /* add r15,8; add r12,-8; je rope_done */
    static const unsigned char count[]={0x8b,0x05,0x8b,0xfd,0xef,0x03, 0x48,0x8d,0x5d,0xd4, 0x48,0x89,0xde,
        0x83,0xf8,0x1e,0x0f,0x94,0xc1,0x83,0xf8,0x19,0x0f,0x94,0xc0};
    return same(spot.rope_next,next,sizeof(next)) && same(spot.rope_count,count,sizeof(count)) &&
        guest_cpu_hook((uintptr_t)image+spot.rope_next,sizeof(next),rope_next_hook_122) && guest_cpu_hook((uintptr_t)image+spot.rope_count,6,rope_count_hook);
}
static int install_ropes(void) {
    static const unsigned char next[]={0x49,0x83,0xc6,0x08, 0x49,0x83,0xc4,0xf8, 0x74,0x86}; /* add r14,8; add r12,-8; je ROPE_DONE */
    static const unsigned char count[]={0x8b,0x05,0x1f,0xa2,0xd1,0x03, 0x48,0x8d,0x5d,0xd4, 0x48,0x89,0xde, /* mov eax,[rate]; lea rbx,[rbp-0x2c]; mov rsi,rbx */
        0x83,0xf8,0x1e,0x0f,0x94,0xc1,0x83,0xf8,0x19,0x0f,0x94,0xc0,0x08,0xc8};
    return ROPE_COUNT+sizeof(count)<=code_size && !memcmp(image+ROPE_NEXT,next,sizeof(next)) && !memcmp(image+ROPE_COUNT,count,sizeof(count)) &&
        guest_cpu_hook((uintptr_t)image+ROPE_NEXT,10,rope_next_hook) && guest_cpu_hook((uintptr_t)image+ROPE_COUNT,6,rope_count_hook);
}
/* The places that get our copies: instructions with an address relative to their end, `op` bytes in front of the address. */
static const struct { uint32_t at; unsigned char op; uint32_t from, to; const char *what; } readers[]={
    {0x2b8a3c4,4,RATE_FLOAT,OUR_RATE,"cloth"},
    {0x2c06edd,2,RATE_NUMBER,OUR_OUTPUT,"picture output"},
    {0x2c37a4f,2,RATE_NUMBER,OUR_RENDER,"renderer"}, {0x2c383b3,2,RATE_NUMBER,OUR_RENDER,"renderer"}, {0x2c392a2,2,RATE_NUMBER,OUR_RENDER,"renderer"},
    {0x2c393dc,2,RATE_NUMBER,OUR_RENDER,"renderer"}, {0x2c3956d,2,RATE_NUMBER,OUR_RENDER,"renderer"}, {0x2c3a243,2,RATE_NUMBER,OUR_RENDER,"renderer"},
    {0x2c3a400,2,RATE_NUMBER,OUR_RENDER,"renderer"}, {0x2c3a440,2,RATE_NUMBER,OUR_RENDER,"renderer"}, {0x2c4b913,2,RATE_NUMBER,OUR_RENDER,"renderer"},
    {0x2c72927,2,RATE_NUMBER,OUR_RENDER,"render thread"},
};
/* The same places in 01.22, out of the log of 28 December: the same instructions in the same order. The ninth and the tenth became one. */
static const struct { uint32_t at; unsigned char op; uint32_t from, to; const char *what; } later_readers[]={
    {0x2bf7820,4,RATE_FLOAT+MOVED_122,0x5336d84,"cloth"},
    {0x2c6832e,2,RATE_NUMBER+MOVED_122,0x5336d8c,"picture output"},
    {0x2c9669f,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"}, {0x2c97053,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"},
    {0x2c97f9f,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"}, {0x2c980da,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"},
    {0x2c98267,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"}, {0x2c99173,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"},
    {0x2c99330,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"}, {0x2ca8dea,2,RATE_NUMBER+MOVED_122,0x5336d88,"renderer"},
    {0x2ccacbc,2,RATE_NUMBER+MOVED_122,0x5336d88,"render thread"},
};
static int redirect_reader(uint64_t at, unsigned op, uint32_t from, uint32_t to, const char *what) {
    const uint64_t address=at+op;
    const unsigned char *code=image+at;
    const int load=address+4<=code_size && (op==2 ? code[0]==0x8b && (code[1]&0xc7)==5 : !memcmp(code,"\xc5\xfa\x10",3) && (code[3]&0xc7)==5) &&
        int_at(address)==(int)(from-(address+4));
    const int32_t distance=(int32_t)(to-(address+4));
    if (load && guest_cpu_patch((uintptr_t)image+address,&distance,4)) return 1;
    printf("2K23 time: %s at 0x%llx keeps the numbers of the game\n",what,(unsigned long long)at);
    return 0;
}
static void redirect_readers(void) {
    static const unsigned char nothing[32];
    if (memcmp(image+spot.data_end,nothing,16) || memcmp(image+spot.our_number,nothing,16)) {
        printf("2K23 time: no place for our numbers, cloth and renderer keep those of the game\n");
        return;
    }
    set_int(spot.our_number,int_at(spot.rate_number)); set_int(spot.our_rate,int_at(spot.rate_float));
    set_int(spot.our_render,int_at(spot.rate_number)); set_int(spot.our_output,int_at(spot.rate_number));
    ours_known=1;
    unsigned done=0; const unsigned most=spot.first ? sizeof(readers)/sizeof(*readers) : sizeof(later_readers)/sizeof(*later_readers);
    for (unsigned i=0;i<most;++i)
        done+=(unsigned)(spot.first ? redirect_reader(readers[i].at,readers[i].op,readers[i].from,readers[i].to,readers[i].what) :
                         redirect_reader(later_readers[i].at,later_readers[i].op,later_readers[i].from,later_readers[i].to,later_readers[i].what));
    printf("2K23 time: cloth and renderer: %u of %u places follow us\n",done,most);
}
static int step_known;
static void print_code(uint64_t row) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char text[257];
    for (int i=0;i<64;++i) {
        const unsigned char *b=image+row+i*3; const unsigned v=(unsigned)b[0]<<16 | (unsigned)b[1]<<8 | b[2];
        for (int k=0;k<4;++k) text[i*4+k]=digits[v>>(18-6*k) & 63];
    }
    text[256]=0;
    printf("CODE64 %llx:%s\n",(unsigned long long)row,text);
}
/* The code is long and always the same: only in the logs of the first starts. */
static int count_code_start(void) {
    const char *state=getenv("GOW3_RATE_STATE");
    char path[1024];
    if (!state || !*state || snprintf(path,sizeof(path),spot.first ? "%s.code-2" : "%s.code-122b",state)>=(int)sizeof(path)) return 1;
    int starts=0;
    FILE *f=fopen(path,"r");
    if (f) { if (fscanf(f,"%d",&starts)!=1) starts=0; fclose(f); }
    if (starts>=3) return 0;
    if ((f=fopen(path,"w"))) { fprintf(f,"%d\n",starts+1); fclose(f); }
    return 1;
}
static int code_wanted(void) { /* the same answer for all of this start */
    static int wanted=-1;
    if (wanted<0) wanted=count_code_start();
    return wanted;
}
static void list_names(void);
/* Every place of the game that uses its frame rate, for the full log, with the code around: first the switch and the steps per
 * picture, then what the renderer does, where the numbers are set, and the rest. */
static void list_clock_users(void) {
    enum { ROW=192, MOST=4000, MOST_ROWS=3400, NUMBERS=(0x511b41c-0x511b3d0)/4+2 }; const uint32_t FIRST=spot.numbers, LAST=spot.numbers_end;
    typedef struct { uint32_t at, place; unsigned char op, order; } Use;
    const uint64_t end=code_size<spot.code_end ? code_size : spot.code_end;
    unsigned char *const printed=calloc(end/ROW/8+2,1);
    Use *const uses=malloc(MOST*sizeof(*uses));
    if (!printed || !uses) { free(printed); free(uses); return; }
    unsigned count=0, fields[NUMBERS]={0};
    for (uint64_t at=6;at+8<=end && count<MOST;++at) {
        if ((image[at-1] & 0xc7)!=0x05) continue; /* an address relative to the next instruction */
        int32_t distance; memcpy(&distance,image+at,4);
        for (int more=0;more<=4;more+=more<2 ? 1 : 2) { /* bytes behind the address: a constant */
            const int64_t place=(int64_t)at+4+more+distance;
            if (place<FIRST || place>=LAST) continue;
            const unsigned op=image[at-2];
            const int store=op==0x89 || op==0x11 || op==0xc7 || op==0x88 || op==0xc6;
            uses[count++]=(Use){(uint32_t)(at-2),(uint32_t)place,(unsigned char)op,
                (unsigned char)(place>=spot.rate_lock && place<spot.step_value ? 0 : place>=spot.rate_limit ? 0 : at>=0x2bf0000 && at<0x2cc0000 ? 1 : store ? 2 : 3)};
            ++fields[(place-FIRST)/4];
            break;
        }
    }
    printf("Clock users: %u places, by number:",count);
    for (unsigned i=0;i<sizeof(fields)/sizeof(*fields);++i) if (fields[i]) printf(" %x: %u",(unsigned)(FIRST+i*4)&0xfff,fields[i]);
    printf("\n");
    if (code_wanted()) {
        if (spot.first) list_names();
        for (unsigned i=0;i<count;++i) printf("Clock place: 0x%x op %02x uses 0x%x\n",uses[i].at,uses[i].op,uses[i].place);
        unsigned rows=0;
        for (unsigned order=0;order<4;++order) for (unsigned i=0;i<count;++i) {
            if (uses[i].order!=order) continue;
            for (uint64_t row=(uses[i].at>ROW ? uses[i].at-ROW : 0)/ROW;row<=(uses[i].at+ROW)/ROW && (row+1)*ROW<=end && rows<MOST_ROWS;++row) {
                if (printed[row/8]>>(row%8) & 1) continue;
                printed[row/8]|=(unsigned char)(1u<<(row%8)); ++rows;
                print_code(row*ROW);
            }
        }
        /* start, console, picture output, and what reads missing data ten times per picture */
        static const uint32_t more[][2]={{0x1b30700,0x1b30c40},{0x1b36500,0x1b36800},{0x2c06b00,0x2c07040},
            {0x2dc5200,0x2dc5480},{0x2dc6c00,0x2dc7100},{0x2dbf880,0x2dbfa40}};
        for (unsigned i=0;spot.first && i<sizeof(more)/sizeof(*more);++i) for (uint64_t row=more[i][0]/ROW;row*ROW<more[i][1] && (row+1)*ROW<=end;++row) print_code(row*ROW);
    }
    free(printed); free(uses);
}
/* Names in the game that sound like what a picture costs (audience, shadows, blur, ...), with the places that use them, for the full
 * log: what a phone could do without has to be found first. */
static int costly_name(const char *text, unsigned length) {
    static const char *const words[]={"crowd","audience","spectator","density","lod","quality","detail","shadow","ssao","occlusion",
        "reflect","ssr","blur","dof","depthoffield","bloom","antialias","taa","fxaa","msaa","tonemap","resolution","upscal","hair",
        "cloth","particle","fps","framerate","frame_rate","movie","video","lightcount","maxlight","volumetric","godray","hdr"};
    char lower[96];
    if (length>=sizeof(lower)) return 0;
    for (unsigned i=0;i<length;++i) lower[i]=(char)(text[i]>='A' && text[i]<='Z' ? text[i]+32 : text[i]);
    lower[length]=0;
    for (unsigned i=0;i<sizeof(words)/sizeof(*words);++i) if (strstr(lower,words[i])) return 1;
    return 0;
}
static void list_names(void) {
    enum { MOST=2500, PLACES=3 };
    typedef struct { uint32_t at, length, users[PLACES], used; } Name;
    const uint64_t end=code_size<DATA_END ? code_size : DATA_END;
    if (end<=CODE_END) return;
    Name *const names=malloc(MOST*sizeof(*names));
    unsigned char *const starts=calloc((end-CODE_END)/8+1,1); /* one bit for each byte: does a name start here? */
    if (!names || !starts) { free(names); free(starts); return; }
    unsigned count=0;
    for (uint64_t at=CODE_END;at<end && count<MOST;) {
        uint64_t stop=at;
        while (stop<end && image[stop]>=0x20 && image[stop]<0x7f) ++stop;
        if (stop<end && !image[stop] && stop-at>=4 && costly_name((const char *)image+at,stop-at<96 ? (unsigned)(stop-at) : 96)) {
            names[count++]=(Name){.at=(uint32_t)at,.length=(uint32_t)(stop-at)};
            starts[(at-CODE_END)/8]|=(unsigned char)(1u<<((at-CODE_END)%8));
        }
        at=stop+1;
    }
    for (uint64_t at=4;at+4<=CODE_END;++at) { /* lea register,[name] */
        if (image[at-2]!=0x8d || (image[at-1] & 0xc7)!=0x05) continue;
        int32_t distance; memcpy(&distance,image+at,4);
        const int64_t place=(int64_t)at+4+distance;
        if (place<CODE_END || place>=(int64_t)end || !(starts[(place-CODE_END)/8]>>((place-CODE_END)%8) & 1)) continue;
        unsigned low=0, high=count;
        while (high-low>1) { const unsigned middle=(low+high)/2; if (names[middle].at<=(uint64_t)place) low=middle; else high=middle; }
        if (names[low].used<PLACES) names[low].users[names[low].used]=(uint32_t)(at-3);
        ++names[low].used;
    }
    printf("Names: %u\n",count);
    for (unsigned i=0;i<count;++i) {
        printf("Name: 0x%x \"%.*s\" %u",names[i].at,(int)names[i].length,(const char *)image+names[i].at,names[i].used);
        for (unsigned k=0;k<names[i].used && k<PLACES;++k) printf(" 0x%x",names[i].users[k]);
        printf("\n");
    }
    free(names); free(starts);
}
static void follow_the_clock(void) {
    const char *wanted=getenv("GOW3_REAL_TIME");
    numbers_known=step_known=same(LOOP,loop_bytes,sizeof(loop_bytes));
    if (!step_known) { printf("2K23 time: another version of the game, it keeps its own clock\n"); return; }
    list_clock_users(); /* before anything is changed */
    if (wanted && *wanted=='0') { printf("2K23 time: off\n"); return; }
    if (!rate_code_known()) { rate_state.plan=GAME_RATE; printf("2K23 rate: the switch of the game was not found\n"); }
    const int installed=guest_cpu_hook((uintptr_t)image+LOOP,LOOP_NEXT-LOOP,loop_hook);
    printf("2K23 time: in a match the physics follow the clock from 20 pictures per second on: %s\n",installed ? "installed" : "not installed");
    if (installed) {
        redirect_readers();
        printf("2K23 time: the ropes take as many steps as the match: %s\n",install_ropes() ? "installed" : "not installed");
    }
}
/* The steps of the game: its main loop goes through a list and calls every object in it once per picture (0x2dbf910). When the
 * loading of a match stops, one of them waits for something. The list tells which ones there are, their numbers what they are
 * at. Read from the thread of the status lines while the game changes the list, so every read may fail. */
enum { TASK_LIST=0x511e728, TASK_FIRST=0x18, TASK_END=0x38, NODE_NEXT=8, NODE_OBJECT=0x18, TASK_CALL=0x10, TASK_ON=0x1c,
    TASKS=400, TASK_WORDS=40 };
typedef struct { uint32_t function, words[TASK_WORDS]; uint64_t object; } GameTask;
static int copy_from(uint64_t address, void *to, size_t size) {
#ifdef __linux__
    struct iovec here={to,size}, there={(void *)(uintptr_t)address,size};
    return address>=0x1000 && process_vm_readv(getpid(),&here,1,&there,1,0)==(ssize_t)size;
#else
    (void)address; (void)to; (void)size;
    return 0;
#endif
}
static int game_tasks(GameTask *tasks) {
    uint64_t list, node; int count=0;
    memcpy(&list,image+TASK_LIST,8);
    if (!list || !copy_from(list+TASK_FIRST,&node,8)) return 0;
    for (int seen=0;seen<4096 && count<TASKS && node!=list+TASK_END;++seen) {
        uint64_t words[(NODE_OBJECT+8)/8], table, function;
        if (!copy_from(node,words,sizeof(words))) break;
        node=words[NODE_NEXT/8];
        GameTask *t=&tasks[count]; t->object=words[NODE_OBJECT/8];
        if (!t->object || !copy_from(t->object,t->words,sizeof(t->words))) continue;
        memcpy(&table,t->words,8);
        if (table-(uintptr_t)image>=code_size || !copy_from(table+TASK_CALL,&function,8) || function-(uintptr_t)image>=code_size) continue;
        if (!(t->words[TASK_ON/4] & 0xff)) continue;
        t->function=(uint32_t)(function-(uintptr_t)image);
        ++count;
    }
    return count;
}
static int by_function(const void *a, const void *b) {
    const uint32_t x=((const GameTask *)a)->function, y=((const GameTask *)b)->function;
    return (x>y)-(x<y);
}
/* A few short lines with the functions, for the copied log; with `all` every number and the code, for the full one. */
static void report_tasks(const char *when, int all) {
    static GameTask tasks[TASKS]; static uint32_t shown[TASKS]; static int shown_count;
    const int count=game_tasks(tasks);
    qsort(tasks,(size_t)count,sizeof(*tasks),by_function);
    char line[280]; int length=0;
    printf("2K23 tasks: %s, %d\n",when,count);
    for (int i=0,same_ones;i<count;i+=same_ones) {
        for (same_ones=1;i+same_ones<count && tasks[i+same_ones].function==tasks[i].function;) ++same_ones;
        length+=snprintf(line+length,sizeof(line)-(size_t)length,same_ones>1 ? " %x*%d" : " %x",tasks[i].function,same_ones);
        if (length>250 || i+same_ones>=count) { printf("2K23 tasks:%s\n",line); length=0; }
    }
    for (int i=0;all && i<count;++i) {
        printf("2K23 task: %x at %llx:",tasks[i].function,(unsigned long long)tasks[i].object);
        for (int k=2;k<TASK_WORDS;++k) printf(" %x",tasks[i].words[k]);
        printf("\n");
        int k=0; while (k<shown_count && shown[k]!=tasks[i].function) ++k;
        if (k<shown_count || shown_count==TASKS) continue;
        shown[shown_count++]=tasks[i].function;
        const uint64_t from=tasks[i].function & ~UINT64_C(63);
        runtime_print_code(from,from+0x600<code_size ? from+0x600 : code_size-192);
    }
    fflush(stdout);
}
/* A match that is being loaded: scene kind 2 and nothing of a match drawn. Reading less than 1 MiB in 10 seconds (music goes
 * on) it has stopped. On 2026-12-25 that happened in two of about fifteen starts, before the first model, with every worker
 * asleep: maybe one that missed its wake-up. So all of them get to look again; that does no harm, a wait may end without a
 * reason. The log tells whether it helped, and else which step of the game waits. */
int runtime_wwe2k23_watch(int kind, int match, uint64_t bytes) {
    static uint64_t before; static int quiet, woken, good_shown;
    const uint64_t read=bytes-before;
    before=bytes;
    if (kind!=2 || match) { quiet=woken=0; return 0; }
    if (read>=1u<<20) {
        if (woken) printf("2K23 loading: it goes on after the threads of the game were woken\n");
        else if (read>=50u<<20 && !good_shown) { good_shown=1; report_tasks("a loading that goes on",0); }
        quiet=woken=0;
        return 0;
    }
    if (++quiet>6) return 0;
    if (quiet<=2) report_tasks("the loading stands still",quiet==1);
    woken=1;
    printf("2K23 loading: nothing read for %d s, %u waiting threads of the game woken\n",quiet*10,runtime_cond_wake_all());
    fflush(stdout);
    return 1;
}
/* A match that freezes with the music going on (log of 2026-12-26, 13:49): at the start of a picture the main thread calls the
 * objects of its list (0x2dbf321), and one of them waits for an event (0xb06620) that nobody opened, together with the thread of the
 * audience. The renderer, the workers and everybody else wait for the main thread, so it can never end by itself. The event is
 * opened then: a flag at 0x18, 0x10 is the condition its waiters sleep on. When another waiter takes it, the next second tries again.
 * Why it stayed closed is not known; the log gets the objects of the list with their code. */
enum { EVENT_WAIT=0xb066e9, LIST_CALLED=0x2dbf334, EVENT_COND=0x10, EVENT_OPEN=0x18, LET_GO_MOST=60 };
static unsigned char *other_game; static uint64_t other_size; /* a game that is not 01.00 */
int runtime_wwe2k23_in_match(void) { return step_known && rate_state.is_match; }
int runtime_wwe2k23_stuck(uint64_t place, uint64_t caller, uint64_t cond, uint64_t event) {
    static uint64_t before; static int let_go, told;
    const uint64_t last=before;
    before=0;
    if (!runtime_wwe2k23_in_match() || !spot.first || place!=EVENT_WAIT || caller!=LIST_CALLED || cond!=event+EVENT_COND) return 0;
    unsigned char flags[2]; /* open; closes by itself behind the first waiter */
    if (!copy_from(event+EVENT_OPEN,flags,sizeof(flags)) || flags[0]>1 || flags[1]>1) return 0;
    before=event;
    if (last!=event || let_go>=LET_GO_MOST) return 0; /* the same one for a second */
    if (!told++) report_tasks("the main thread waits for an event",1);
    ++let_go;
    atomic_store((_Atomic unsigned char *)(uintptr_t)(event+EVENT_OPEN),1);
    const unsigned woken=runtime_cond_wake_all();
    printf("2K23 freeze: the main thread waited for an event nobody opened (%llx, %u %u): opened, %u threads woken\n",
           (unsigned long long)event,flags[0],flags[1],woken);
    fflush(stdout);
    return 1;
}
int runtime_wwe2k23_status(void) {
    static int alive;
    if ((step_known || other_game) && alive<3 && ++alive==3) note_size(NULL); /* half a minute: this size of the picture works */
    if (!step_known) return 0;
    static unsigned loops_before, steps_before;
    if (!spot.first) {
        const unsigned now=atomic_load(&loops), steps=atomic_load(&loop_steps);
        printf("Status: game %s, %s, plan \"%s\"; its frame rate is %d%s, step %.1f ms; ropes %u; %u steps for %u pictures (1: %u, 2: %u, 3: %u)\n",spot.version,
               !numbers_known ? "clock not known yet" : rate_state.is_match ? "a match" : "no match",plan_names[rate_state.plan],int_at(spot.rate_number),
               int_at(spot.rate_lock) ? " (switch on)" : "",(double)float_at(spot.step_value)*1000,atomic_load(&rope_steps),steps-steps_before,now-loops_before,
               atomic_exchange(&steps_seen[1],0),atomic_exchange(&steps_seen[2],0),atomic_exchange(&steps_seen[3],0));
        print_numbers("now");
        loops_before=now; steps_before=steps;
        return 1;
    }
    uint32_t raw[(0x511b418-0x511b3d0)/4];
    memcpy(raw,image+0x511b3d0,sizeof(raw));
    const unsigned now=atomic_load(&loops), steps=atomic_load(&loop_steps);
    uint64_t scene; memcpy(&scene,image+SCENE,8);
    int kind=0; if (scene) memcpy(&kind,(const void *)(uintptr_t)(scene+SCENE_KIND),4);
    printf("Status: %s, plan \"%s\", scene kind %d; the game measured %.1f ms for the last picture; its frame rate is %d%s, step %.1f ms; ropes %u, cloth %.0f, renderer %d; "
           "%u steps for %u pictures (1: %u, 2: %u, 3: %u); raw",rate_state.is_match ? "a match" : "no match",plan_names[rate_state.plan],kind,(double)float_at(0x4fa2e10)*1000,
           int_at(spot.rate_number),int_at(spot.rate_lock) ? " (switch on)" : "",(double)float_at(spot.step_value)*1000,atomic_load(&rope_steps),(double)float_at(OUR_RATE),
           int_at(OUR_RENDER),steps-steps_before,now-loops_before,atomic_exchange(&steps_seen[1],0),atomic_exchange(&steps_seen[2],0),atomic_exchange(&steps_seen[3],0));
    for (unsigned i=0;i<sizeof(raw)/sizeof(*raw);++i) printf(" %x",raw[i]);
    printf("\n");
    loops_before=now; steps_before=steps;
    uint64_t count, bytes; runtime_file_totals(&count,&bytes);
    return 1+runtime_wwe2k23_watch(kind,rate_state.is_match,bytes);
}
/* A game with the update (01.22 on 27 December) has all of its code somewhere else: none of the places above holds, the match ran at
 * 1920x1080 and 10 to 27 FPS instead of 30. The size of the picture is found by its code. The other places are looked for all at once,
 * by what does not change with the address ("??": a distance to data or to other code), and go to the log with the code around them. */
static const struct { const char *name; uint32_t at; const char *code; } places[]={
    {"loop",LOOP,"48 8b 05 ?? ?? ?? ?? ff 05 ?? ?? ?? ?? 48"},
    {"loop, wider",LOOP,"48 8b 05 ?? ?? ?? ?? ff 05"},
    {"rate switch",LOCK_CHECK,"83 3d ?? ?? ?? ?? 00 74 37"},
    {"rope next",ROPE_NEXT,"49 83 c6 08 49 83 c4 f8 74 86"},
    {"rope count",ROPE_COUNT,"8b 05 ?? ?? ?? ?? 48 8d 5d d4 48 89 de 83 f8 1e 0f 94 c1 83 f8 19 0f 94 c0 08 c8"},
    {"list",SITE,"41 8b 96 c4 00 00 00 49 8b 8e b0 00 00 00 48 8d 43 68 48 8d 14 d5 f8 ff ff ff"},
    {"unpacked",UNPACKED,"49 89 5c 24 20 45 89 7c 24 4c"},
    {"reader",READER_CALL,"4c 89 e7 ff d0 84 c0 0f 84 ?? 00 00 00"},
    {"chunk",CHUNK,"81 fa 41 4f 4e 45 48 89 8d ?? ff ff ff"},
    {"materials",SET_MATERIALS,"55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec e8 00 00 00 48 8b 0d ?? ?? ?? ?? 48 85 f6 48 8b 01 48 89 45 d0 0f 84"},
    {"second",SET_SECOND,"55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 48 48 8b 0d ?? ?? ?? ?? 48 85 f6 48 8b 01 48 89 45 d0 0f 84"},
    {"bones",BONES,"48 c7 c0 50 ff ff ff 48 8b 8b 98 03 00 00"},
    {"muscle origin",MUSCLE_ORIGIN,"49 8b 87 58 02 00 00 41 8b 4f 74 48 8b 80 d0 00 00 00"},
    {"muscle move",0xe30e90,"55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 e4 e0 48 81 ec 80 02 00 00 48 8b 05 ?? ?? ?? ?? 49 89 cc"},
    {"video opened",VIDEO_OPENED-9,"83 f8 03 0f 85 ?? 00 00 00 8b 43 48 c7 43 48 00 00 00 00"},
    {"take size",TAKE_SIZE,"41 8b 9e ?? ?? 00 00 85 db 78 0e"},
    {"change size",CHANGE_SIZE,"8b 0d ?? ?? ?? ?? 8d 41 ff"},
};
enum { PLACE_COUNT=sizeof(places)/sizeof(*places), PLACE_BYTES=64, PLACE_HITS=6 };
/* The pattern as bytes, -1 for "??". Returns how many. */
static int place_bytes(const char *code, int *out) {
    int count=0;
    for (;*code && count<PLACE_BYTES;code+=2+(code[2]==' ')) out[count++]=*code=='?' ? -1 : (int)strtoul((char[3]){code[0],code[1],0},NULL,16);
    return count;
}
unsigned runtime_wwe2k23_find(const unsigned char *code, uint64_t size, const char *pattern, uint64_t *hits, unsigned most) {
    int bytes[PLACE_BYTES]; const int count=place_bytes(pattern,bytes); unsigned found=0;
    if (size<(uint64_t)count) return 0;
    const unsigned char *at=code, *const last=code+size-count;
    while (at<=last && (at=memchr(at,bytes[0],(size_t)(last-at)+1))) {
        int i=1;
        while (i<count && (bytes[i]<0 || at[i]==bytes[i])) ++i;
        if (i==count) { if (found<most) hits[found]=(uint64_t)(at-code); ++found; }
        ++at;
    }
    return found;
}
/* A place that changed a little has no exact hit: then the most similar ones, at most a quarter of the bytes different. */
unsigned runtime_wwe2k23_similar(const unsigned char *code, uint64_t size, const char *pattern, uint64_t *hits, unsigned *different, unsigned most) {
    int bytes[PLACE_BYTES]; const int count=place_bytes(pattern,bytes); int fixed=0; unsigned found=0;
    for (int i=0;i<count;++i) fixed+=bytes[i]>=0;
    if (size<(uint64_t)count || fixed<8) return 0;
    unsigned worst=(unsigned)fixed/4;
    for (uint64_t at=0;at+(uint64_t)count<=size;++at) {
        unsigned wrong=0;
        for (int i=0;i<count && wrong<=worst;++i) wrong+=bytes[i]>=0 && code[at+(uint64_t)i]!=bytes[i];
        if (wrong>worst) continue;
        unsigned k=found<most ? found++ : most-1; /* sorted, the best first */
        while (k && different[k-1]>wrong) { hits[k]=hits[k-1]; different[k]=different[k-1]; --k; }
        hits[k]=at; different[k]=wrong;
        if (found==most) { if (!different[most-1]) break; worst=different[most-1]-1; }
    }
    return found;
}
static void print_around(uint64_t at) {
    runtime_print_code(at>0x400 ? (at-0x400)&~UINT64_C(63) : 0,at+0x800<other_size ? at+0x800 : other_size-192);
}
static void *find_places(void *unused) {
    (void)unused;
    /* The code alone: what comes behind it is found by the code. */
    for (unsigned i=0;i<PLACE_COUNT;++i) {
        uint64_t hits[PLACE_HITS]; unsigned different[PLACE_HITS]={0};
        unsigned found=runtime_wwe2k23_find(other_game,other_size,places[i].code,hits,PLACE_HITS);
        const int exact=found>0;
        if (!exact) found=runtime_wwe2k23_similar(other_game,other_size,places[i].code,hits,different,PLACE_HITS);
        printf("2K23 place: %s, 0x%x in 01.00: %s %u",places[i].name,places[i].at,exact ? "found" : "similar",found);
        for (unsigned k=0;k<found && k<PLACE_HITS;++k) printf(exact ? " 0x%llx" : " 0x%llx (%u)",(unsigned long long)hits[k],different[k]);
        printf("\n");
        for (unsigned k=0;found<=PLACE_HITS && k<found;++k) print_around(hits[k]);
        fflush(stdout);
    }
    return NULL;
}
/* The size of the picture in a version where the code in front of SIZE_CODE is not the same to the byte: the height of the screen is
 * compared with 1081, and close behind it 1920 and 1080 are loaded, perhaps also 3200 and 1800. Only when there is exactly one such place. */
typedef struct { uint32_t place; uint32_t value; } SizeNumber;
enum { SIZE_NUMBERS=8, SIZE_NEAR=112 };
unsigned runtime_wwe2k23_size_places(const unsigned char *code, uint64_t size, SizeNumber *numbers, uint64_t *compared) {
    unsigned places_found=0, count=0;
    for (uint64_t at=8;at+4+SIZE_NEAR+4<=size;++at) {
        if (code[at]!=0x39 && code[at]!=0x38) continue;
        const uint32_t height=word(code+at);
        if (height!=1081 && height!=1080) continue;
        int compare=code[at-1]==0x3d; /* cmp eax,1081 */
        for (unsigned back=2;back<=6 && !compare;++back) compare=code[at-back]==0x81 && (code[at-back+1]&0x38)==0x38 && /* cmp register or memory */
            back==((code[at-back+1]>>6)==3 ? 2u : (code[at-back+1]&0xc7)==5 ? 6u : (code[at-back+1]>>6)==1 ? ((code[at-back+1]&7)==4 ? 4u : 3u) :
                   (code[at-back+1]>>6)==2 ? 6u : ((code[at-back+1]&7)==4 ? 3u : 2u));
        if (!compare) continue;
        SizeNumber here[SIZE_NUMBERS]; unsigned n=0; int width_seen=0, height_seen=0;
        for (uint64_t k=at+4;k<at+4+SIZE_NEAR && n<SIZE_NUMBERS;++k) {
            if ((code[k]&0xf8)!=0xb8) continue; /* mov register,number */
            const uint32_t value=word(code+k+1);
            if (value!=1920 && value!=1080 && value!=3200 && value!=1800 && value!=3840 && value!=2160) continue;
            here[n++]=(SizeNumber){(uint32_t)(k+1),value}; width_seen|=value==1920; height_seen|=value==1080;
            k+=4;
        }
        if (!width_seen || !height_seen) continue;
        if (!places_found++) { memcpy(numbers,here,sizeof(here)); count=n; *compared=at; }
    }
    return places_found==1 ? count : 0;
}
static void set_size_elsewhere(const char *wanted) {
    unsigned width, height;
    SizeNumber numbers[SIZE_NUMBERS]; uint64_t compared=0;
    const unsigned count=runtime_wwe2k23_size_places(other_game,other_size,numbers,&compared);
    if (!count) printf("2K23 picture: the code of the size was not found\n");
    else if (wanted && sscanf(wanted,"%ux%u",&width,&height)==2 && width>=640 && height>=360 && width<=3840 && height<=2160 && !(width%2) && !(height%2)) {
        if (size_failed(wanted)) {
            printf("2K23 picture: the last start with %s ended at once, the game keeps its own size this time\n",wanted);
            note_size(NULL);
            return;
        }
        note_size(wanted);
        unsigned done=0;
        for (unsigned i=0;i<count;++i) {
            const uint32_t value=numbers[i].value==1920 || numbers[i].value==3200 || numbers[i].value==3840 ? width : height;
            done+=guest_cpu_patch((uintptr_t)other_game+numbers[i].place,&value,4)!=0;
        }
        picture_width=width; picture_height=height;
        printf("2K23 picture: %ux%u set at 0x%llx, %u of %u numbers\n",width,height,(unsigned long long)compared,done,count);
    }
    if (!code_wanted()) return;
    if (count) { print_around(compared); return; }
    /* For the next build: where 1920 and 1080 stand close together. */
    unsigned shown=0; uint64_t last=0;
    for (uint64_t at=1;at+200<=other_size && shown<24;++at) {
        if (word(other_game+at)!=1920 || (last && at-last<0x400)) continue;
        for (uint64_t k=at>64 ? at-64 : 0;k<at+64;++k) if (word(other_game+k)==1080) {
            printf("2K23 picture: 1920 and 1080 at 0x%llx\n",(unsigned long long)at);
            runtime_print_code(at>0x100 ? (at-0x100)&~UINT64_C(63) : 0,at+0x180<other_size ? at+0x180 : other_size-192);
            ++shown; last=at;
            break;
        }
    }
}
/* How many places ask for the switch to 30: cmp [lock],0 with a jump behind it. */
static unsigned lock_users(void) {
    unsigned count=0;
    const uint64_t end=code_size<spot.code_end ? code_size : spot.code_end;
    for (uint64_t at=0;at+9<=end;++at)
        if (image[at]==0x83 && image[at+1]==0x3d && !image[at+6] && (int64_t)at+7+int_at(at+2)==(int64_t)spot.rate_lock &&
            (image[at+7]==0x74 || image[at+7]==0x75 || image[at+7]==0x0f)) ++count;
    return count;
}
static int clock_122_there(const unsigned char *base, uint64_t size) {
    static const unsigned char loop[]={0x48,0x8b,0x05,0x36,0x6c,0xa3,0x03, 0xff,0x05,0xa8,0x27,0x64,0x03}; /* mov rax,[loop_value]; inc [..] */
    static const unsigned char step[]={0xc5,0xfa,0x10,0x05,0x8b,0x46,0x86,0x04};                          /* vmovss xmm0,[step_value] */
    return size>=clock_122.rope_count+64 && !memcmp(base+clock_122.loop,loop,sizeof(loop)) && !memcmp(base+0xace5ed,step,sizeof(step));
}
static void follow_the_clock_122(void) {
    enum { FEWEST_LOCKS=8 };
    const char *wanted=getenv("GOW3_REAL_TIME");
    list_clock_users(); /* before anything is changed */
    if (wanted && *wanted=='0') { printf("2K23 time: off\n"); return; }
    const unsigned locks=lock_users();
    printf("2K23 rate: %u places ask for the switch to 30\n",locks);
    if (locks<FEWEST_LOCKS) { rate_state.plan=GAME_RATE; printf("2K23 rate: the switch of the game was not found\n"); }
    step_known=guest_cpu_hook((uintptr_t)image+spot.loop,spot.loop_next-spot.loop,loop_hook);
    printf("2K23 time: in a match the physics follow the clock from 20 pictures per second on: %s\n",step_known ? "installed" : "not installed");
    if (!step_known) return;
    redirect_readers();
    printf("2K23 time: the ropes take as many steps as the match: %s\n",install_ropes_122() ? "installed" : "not installed");
}
enum { GAME_CODE_LEAST=0x3000000 }; /* 2K23 has more than 50 MB of code; the other games of this runtime have less */
/* WWE 2K19 (CUSA12320, found in 01.04 on 2026-12-31; the same bytes are looked for in every version): the size the game
 * draws at. As in 2K23, a phone spends about 40 ms on one 1920x1080 picture of a match (10 to 14 FPS), so the setting
 * "Rendering resolution" goes in here. The screen keeps its 1920x1080 (the pair in rsi); only the drawing size changes:
 *   mov edx,1920; mov ecx,3200; mov edi,1080; ...; cmove ecx,edx; mov edx,1800; ...; cmove edx,edi;
 *   mov rsi,1080:1920; lea rdi,[rbx+0x974]; mov [rbx+0x980],ecx; mov [rbx+0x984],edx; mov [rbx+0x988],rsi */
static const unsigned char k19_start[]={0xba,0x80,0x07,0,0, 0xb9,0x80,0x0c,0,0, 0xbf,0x38,0x04,0,0};
static const unsigned char k19_pro_height[]={0xba,0x08,0x07,0,0};
static const unsigned char k19_store[]={0x48,0xbe,0x80,0x07,0,0,0x38,0x04,0,0, 0x48,0x8d,0xbb,0x74,0x09,0,0,
    0x89,0x8b,0x80,0x09,0,0, 0x89,0x93,0x84,0x09,0,0};
enum { K19_PRO_HEIGHT=0x2f, K19_STORE=0x43, K19_REACH=0x60 };
/* One list in the log of what the 2K23 work does in 2K19 (the detector the author asked for): the renderer's parts work for every
 * game, the fixes in the game's own code are written for the code of 2K23 and are looked for in 2K19 by find_places. */
static void wwe2k19_fix_check(int picture) {
    printf("2K19 fix check: drawing size of the setting: %s\n",picture ? "on" : "OFF");
    printf("2K19 fix check: frame generation, steady FPS, fast pictures, speed test, power hints, memory saving, driver choice: on (renderer, every game)\n");
    printf("2K19 fix check: frame limit from the game's flip rate, or 30 with frame generation: on\n");
    printf("2K19 fix check: game's own 30 FPS switch, clock, ropes and cloth steps: not in 2K19 (2K23 code; places looked for below)\n");
    printf("2K19 fix check: damaged models, materials, bones, muscles, videos, empty list: not in 2K19 (2K23 code; 2K19 files check clean)\n");
}
static int wwe2k19_picture(unsigned char *base, uint64_t size, const char *wanted) {
#ifdef _WIN32
    (void)base; (void)size; (void)wanted; return 0;
#else
    const unsigned char *found=NULL; unsigned hits=0;
    for (const unsigned char *at=base; (at=memmem(at,(size_t)(base+size-at),k19_start,sizeof(k19_start)));++at) {
        if ((uint64_t)(at-base)+K19_REACH>size || memcmp(at+K19_PRO_HEIGHT,k19_pro_height,sizeof(k19_pro_height)) ||
            memcmp(at+K19_STORE,k19_store,sizeof(k19_store))) continue;
        if (!hits++) found=at;
    }
    if (hits!=1) { if (hits) printf("2K19 picture: the size code is there %u times, the game keeps its own size\n",hits); return 0; }
    const uint64_t place=(uint64_t)(found-base);
    unsigned width, height;
    if (!wanted || !*wanted || sscanf(wanted,"%ux%u",&width,&height)!=2 || width<640 || height<360 || width>3840 || height>2160 ||
        width%2 || height%2) {
        printf("2K19 picture: size code at 0x%llx, no size wanted (\"%s\"), the game keeps 1920x1080\n",(unsigned long long)place,
               wanted ? wanted : "");
        return 1;
    }
    if (width==1920 && height==1080) { printf("2K19 picture: 1920x1080, as the game draws by itself\n"); return 1; }
    /* 2026-12-31: with 960x540 every match froze (the graphics chip needed 11 s a picture, then it was lost), twice; 1280x720 ran.
     * 1920x1080 and 1280x720 ran at the same speed (12 to 15 FPS), so a smaller size gives nothing yet: 1280x720 at least. */
    if (width<1280 || height<720) {
        printf("2K19 picture: %ux%u froze matches, 1280x720 is used (smaller sizes were not faster)\n",width,height);
        width=1280; height=720; wanted="1280x720";
    }
    if (size_failed(wanted)) {
        printf("2K19 picture: the last start with %s ended at once, the game keeps 1920x1080 this time\n",wanted);
        note_size(NULL);
        return 1;
    }
    if (guest_cpu_ahead()) {
        printf("2K19 picture: ahead-of-time code is on, so the size cannot be set (the game draws at 1920x1080). Turn it off for %s\n",wanted);
        return 1;
    }
    note_size(wanted);
    const uint32_t w=width, h=height;
    const int set=guest_cpu_patch((uintptr_t)found+1,&w,4) && guest_cpu_patch((uintptr_t)found+6,&w,4) &&
        guest_cpu_patch((uintptr_t)found+11,&h,4) && guest_cpu_patch((uintptr_t)found+K19_PRO_HEIGHT+1,&h,4);
    if (set) { picture_width=w; picture_height=h; }
    printf("2K19 picture: %ux%u %s at 0x%llx (the screen stays 1920x1080)\n",width,height,set ? "set" : "could not be set",
           (unsigned long long)place);
    wwe2k19_fix_check(set);
    fflush(stdout);
    return 1;
#endif
}
static void other_version(unsigned char *base, uint64_t size) {
    if (other_game || size<GAME_CODE_LEAST) return; /* another game */
    other_game=base; other_size=size;
    const int known=clock_122_there(base,size);
    printf("2K23 version: NOT 01.00%s\n",known ? ", it is 01.22: size of the picture, clock and ropes are set for it; the checks for damaged files are only in 01.00" :
           ". The fixes of this port are made for 01.00; here only the size of the picture is set");
    image=base; code_size=size;
    if (known) spot=clock_122;
    int exact=0;
#ifndef _WIN32
    exact=memmem(base,size,size_bytes,sizeof(size_bytes))!=NULL;
#endif
    if (exact) set_picture_size(getenv("GOW3_GAME_RES"));
    else if (!known && wwe2k19_picture(base,size,getenv("GOW3_GAME_RES"))) {} /* WWE 2K19: its own size code */
    else set_size_elsewhere(getenv("GOW3_GAME_RES"));
    if (known) follow_the_clock_122(); else image=NULL;
    fflush(stdout);
#ifndef _WIN32
    pthread_t thread;
    if (code_wanted() && !pthread_create(&thread,NULL,find_places,NULL)) pthread_detach(thread);
#endif
}
void runtime_wwe2k23_install(unsigned char *base, uint64_t size) {
    if (image) return;
    if (size<CHECK+sizeof(site_bytes) || memcmp(base+CHECK,site_bytes,sizeof(site_bytes))) { other_version(base,size); return; }
    image=base; code_size=size;
    set_picture_size(getenv("GOW3_GAME_RES"));
    follow_the_clock();
    printf("2K23 fixes: list check %s\n",guest_cpu_hook((uintptr_t)base+SITE,SITE_SIZE,list_hook) ? "installed" : "not installed");
    const int data=same(UNPACKED,unpacked_bytes,sizeof(unpacked_bytes)) && same(READER_CALL,reader_bytes,sizeof(reader_bytes)) &&
        same(CHUNK,chunk_bytes,sizeof(chunk_bytes)) && same(MODEL_RETURN,model_return_bytes,sizeof(model_return_bytes)) &&
        guest_cpu_hook((uintptr_t)base+UNPACKED,5,unpacked_hook) && guest_cpu_hook((uintptr_t)base+READER_CALL,5,reader_hook) &&
        guest_cpu_hook((uintptr_t)base+READER_RETURN,2,result_hook) &&
        guest_cpu_hook((uintptr_t)base+CHUNK,6,chunk_hook) &&
        same(SET_MATERIALS,set_materials_bytes,sizeof(set_materials_bytes)) && same(SET_SECOND,set_second_bytes,sizeof(set_second_bytes)) &&
        guest_cpu_hook((uintptr_t)base+SET_MATERIALS,4,set_materials_hook) && guest_cpu_hook((uintptr_t)base+SET_SECOND,4,set_second_hook);
    printf("2K23 fixes: damaged data check %s\n",data ? "installed" : "not installed");
    printf("2K23 fixes: missing bones %s\n",same(BONES,bones_bytes,sizeof(bones_bytes)) &&
           guest_cpu_hook((uintptr_t)base+BONES,7,bones_hook) ? "installed" : "not installed");
    printf("2K23 fixes: missing muscles %s\n",same(MUSCLE_ORIGIN,muscle_origin_bytes,sizeof(muscle_origin_bytes)) &&
           same(0xe30e90,muscle_start_bytes,sizeof(muscle_start_bytes)) &&
           guest_cpu_hook((uintptr_t)base+MUSCLE_ORIGIN,7,muscle_origin_hook) &&
           guest_cpu_hook((uintptr_t)base+MUSCLE_MOVE,3,muscle_move_hook) ? "installed" : "not installed");
    printf("2K23 fixes: videos that do not open %s\n",same(VIDEO_OPENED-9,video_opened_bytes,sizeof(video_opened_bytes)) &&
           same(VIDEO_WAIT,video_wait_bytes,sizeof(video_wait_bytes)) &&
           guest_cpu_hook((uintptr_t)base+VIDEO_OPENED,3,video_hook) ? "installed" : "not installed");
}
