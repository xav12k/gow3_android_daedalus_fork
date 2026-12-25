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
typedef struct { uint64_t key; uint32_t group, size, material_size; unsigned char *data, *materials; } Standin;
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
                if (fread(s.materials,1,head.material_size,f)==head.material_size) s.material_size=head.material_size;
                else s.materials=NULL;
            }
            standin_bytes+=(size_t)head.size+head.material_size;
            standins[standin_count++]=s;
            printf("2K23 stand-in: %s from the last start, %u bytes, materials %u\n",name,s.size,s.material_size);
        }
        fclose(f);
    }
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
    int known=standin_count==STANDINS || standin_bytes+size>STANDIN_ALL;
    for (int i=0;i<standin_count && !known;++i) known=size_ratio(standins[i].size,size)<1.25;
    unsigned char *copy=known ? NULL : runtime_low_map(size,3);
    if (copy) {
        memcpy(copy,data,size);
        standins[standin_count]=(Standin){key,group,size,0,copy,NULL};
        standin_bytes+=size;
        standin_save(standin_count++);
        printf("2K23 stand-in: %s kept, %u bytes, %d bones\n",name,size,bones);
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
        const double ratio=size_ratio(standins[i].size,size)*(standins[i].group==group ? 1 : 1.5);
        if (ratio<=3 && (best<0 || ratio<best_ratio)) { best=i; best_ratio=ratio; }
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
/* Keeps the materials of a kept model. */
static void standin_materials(uint64_t model, uint64_t request) {
    if (!standin_count || standin_of(model)>=0) return;
    const uint64_t key=request_key(model+MODEL_KEY);
    const uint32_t size=request_size(request);
    pthread_mutex_lock(&standin_lock);
    for (int i=0;i<standin_count;++i) {
        Standin *s=&standins[i];
        if (s->key!=key || s->materials || !size || size>STANDIN_MAX || standin_bytes+size>STANDIN_ALL) continue;
        uint64_t data; memcpy(&data,(const void *)(uintptr_t)(request+REQUEST_DATA),8);
        unsigned char *copy=materials_room(size);
        if (!copy) break;
        memcpy(copy,(const void *)(uintptr_t)data,size);
        s->material_size=size; s->materials=copy; standin_bytes+=size;
        standin_save(i);
        printf("2K23 stand-in: materials kept, %u bytes\n",size);
        break;
    }
    pthread_mutex_unlock(&standin_lock);
}
static uint64_t reader_of(uint64_t request) {
    uint64_t type_info, reader;
    memcpy(&type_info,(const void *)(uintptr_t)(request+REQUEST_TYPE),8);
    memcpy(&reader,(const void *)(uintptr_t)(type_info+8),8);
    return reader;
}
static void call_reader(GuestRegs *regs, uint64_t request) {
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
    const char *why=unpack_failed==request ? "unpacking failed" : lettered_type(type,start) && start!=type ? "wrong start" : NULL;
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
static void set_materials_hook(GuestRegs *regs) {
    const uint64_t request=regs->gpr[GUEST_RSI], model=regs->gpr[GUEST_RDI];
    if (request && (find_failed(request) || !has_end(request))) {
        const int i=standin_of(model);
        if (i>=0 && standins[i].materials) regs->gpr[GUEST_RSI]=(uintptr_t)standins[i].materials-REQUEST_BYTES;
        else { note_without("materials"); regs->gpr[GUEST_RSI]=0; }
    } else if (request && model) standin_materials(model,request);
    start_function(regs,SET_MATERIALS);
}
static void set_second_hook(GuestRegs *regs) {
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
/* The size of the picture the game draws, 1920x1080 on a PS4 and 3200x1800 on a PS4 Pro with a 4K screen (it stretches
 * that to the screen itself, with the menus on top). A phone spends 50 ms on one 1920x1080 picture of a match, so the
 * setting "Rendering resolution" (GOW3_GAME_RES=<width>x<height>) goes in here:
 *   mov eax,3200; mov ecx,1920; mov edx,1080; lea rsi,[rbp-0x90]; cmovae ecx,eax; mov eax,1800; cmovae edx,eax;
 *   mov [width],ecx; mov [height],edx */
enum { SIZE_CODE=0x1b3077e };
static const unsigned char size_bytes[]={0xb8,0x80,0x0c,0,0, 0xb9,0x80,0x07,0,0, 0xba,0x38,0x04,0,0,
    0x48,0x8d,0xb5,0x70,0xff,0xff,0xff, 0x0f,0x43,0xc8, 0xb8,0x08,0x07,0,0, 0x0f,0x43,0xd0, 0x89,0x0d};
static void set_picture_size(const char *wanted) {
    unsigned width=0, height=0;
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
    memcpy(bytes+1,&w,4); memcpy(bytes+6,&w,4); memcpy(bytes+11,&h,4); memcpy(bytes+26,&h,4);
    printf("2K23 picture: %ux%u %s at 0x%llx\n",width,height,guest_cpu_patch((uintptr_t)code,bytes,sizeof(bytes)) ? "set" : "could not be set",
           (unsigned long long)(code-image));
}
/* The clock of a match. The main loop at 0xab2932 runs once for every picture and measures how long the last one took (at most
 * 1/6 s). But the physics (0x2d3d6d0), the ropes (0x14011b3) and cloth and hair (0x2b8a3c4) do not get that time: they use the
 * frame rate the game has chosen, 60 in a match and 30 in some scenes, as a number (0x511b3d8), as a step in seconds (0x511b3e0)
 * and as a float (0x511b3e4). At 30 pictures per second all of them ran at half speed in a match.
 *
 * Only the step is written in place: the time that has really passed, in whole 1/60 s: 1 at 60 pictures per second, 2 at 30, in
 * turns in between. Not more than MOST_STEPS, below 20 pictures per second it gets slower as before: longer steps are not safe
 * for the physics. The number and the float stay as they are: the number also chooses between ways of working (0x2bedece: is it
 * 60?), and with 30 written there the loading of a match never ended (build of 2026-12-25, 16:05). Ropes and cloth read
 * copies of ours instead (OUR_NUMBER, OUR_RATE), in the unused end of the last page of the game's data.
 *
 * All of this only while a match is drawn (MATCH_DRAWS for each picture; menus and loading stay below 210, matches above 440):
 * everything else sees the numbers of the game. GOW3_REAL_TIME=0 leaves the game alone. */
enum { LOOP=0xab295c, LOOP_NEXT=0xab2963, LOOP_VALUE=0x42f8040, RATE_NUMBER=0x511b3d8, STEP_VALUE=0x511b3e0, RATE_FLOAT=0x511b3e4,
    DATA_END=0x511ef30, OUR_NUMBER=0x511ef80, OUR_RATE=0x511ef84, CODE_END=0x31d6000, MOST_STEPS=3, MATCH_DRAWS=320 };
static const unsigned char loop_bytes[]={0x48,0x8b,0x05,0xdd,0x56,0x84,0x03, 0xff,0x05,0x1f,0xe2,0x45,0x03}; /* mov rax,[..]; inc [..] */
/* How many steps of the game this picture stands for. `behind` is what is left over, for the next one. */
unsigned runtime_wwe2k23_steps(double passed, double step, double *behind) {
    if (!(passed>=0) || passed>0.25) { *behind=0; return 1; } /* loading, or back from the menu of the phone */
    const double due=*behind+passed;
    double steps=(double)(long)(due/step+0.5);
    if (steps<1) steps=1;
    if (steps>MOST_STEPS) steps=MOST_STEPS;
    *behind=due-steps*step;
    if (*behind>step) *behind=step;
    if (*behind<-step) *behind=-step;
    return (unsigned)steps;
}
static atomic_uint loops, loop_steps;
static atomic_int in_match;
typedef struct { int number; float step, rate; } FrameRate; /* the three numbers of the game */
static FrameRate read_rate(void) {
    FrameRate r;
    memcpy(&r.number,image+RATE_NUMBER,4); memcpy(&r.step,image+STEP_VALUE,4); memcpy(&r.rate,image+RATE_FLOAT,4);
    return r;
}
static int near_to(double a, double b) { return a-b<b*0.02 && b-a<b*0.02; }
/* Is a match drawn? Looked at twice a second; on after two looks, off after one. */
static int match_drawn(double now) {
    static double since; static uint64_t draws_before; static unsigned pictures, heavy; static int is_match;
    ++pictures;
    if (now-since<0.5) return is_match;
    const uint64_t draws=gow3gpu_draw_count();
    heavy=draws-draws_before>=(uint64_t)MATCH_DRAWS*pictures ? heavy+1 : 0;
    since=now; draws_before=draws; pictures=0;
    is_match=heavy>=2;
    atomic_store(&in_match,is_match);
    return is_match;
}
static void loop_hook(GuestRegs *regs) {
    static double last, behind, average=1/60.0;
    static float own_step, written; /* what the game has chosen, and what stands there now */
    static int slow;
    uint64_t value;
    memcpy(&value,image+LOOP_VALUE,8);
    regs->gpr[GUEST_RAX]=value;
    regs->rip=(uintptr_t)image+LOOP_NEXT;
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC,&time);
    const double now=(double)time.tv_sec+(double)time.tv_nsec/1e9, passed=now-last;
    last=now;
    if (passed>0 && passed<0.25) average+=(passed-average)*0.05;
    slow=average>(slow ? 1/52.0 : 1/43.0);
    const FrameRate rate=read_rate();
    if (memcmp(&rate.step,&written,4)) own_step=rate.step; /* the game has set it */
    float step=own_step, our_rate=rate.rate;
    int our_number=rate.number;
    unsigned steps=1;
    if (match_drawn(now) && rate.number>=24 && rate.number<=60 && near_to((double)own_step*rate.number,1)) {
        steps=runtime_wwe2k23_steps(passed,1/60.0,&behind);
        if (steps>1 || rate.number<60) {
            step=(float)steps/60;
            uint32_t bits; memcpy(&bits,&step,4); ++bits; memcpy(&step,&bits,4); /* a hair more: the game's own 1/30 stays recognizable */
        }
        if (slow && our_number>30) our_number=30;
        if (near_to((double)rate.rate,rate.number)) our_rate=steps>1 ? 30 : 60; /* cloth: never a longer step than the game's own */
    } else behind=0;
    if (memcmp(&rate.step,&step,4)) memcpy(image+STEP_VALUE,&step,4);
    written=step;
    memcpy(image+OUR_NUMBER,&our_number,4); memcpy(image+OUR_RATE,&our_rate,4);
    atomic_fetch_add(&loops,1); atomic_fetch_add(&loop_steps,steps);
}
/* The places that get our copies: instructions with an address relative to their end. */
static const struct { uint32_t at; unsigned char size, op[4], op_size; uint32_t from, to; const char *what; } readers[]={
    {0x14011b3,6,{0x8b,0x05},2,RATE_NUMBER,OUR_NUMBER,"ropes"},
    {0x2b8a3c4,8,{0xc5,0xfa,0x10,0x05},4,RATE_FLOAT,OUR_RATE,"cloth"},
};
static void redirect_readers(void) {
    const FrameRate rate=read_rate();
    static const unsigned char nothing[16];
    if (memcmp(image+DATA_END,nothing,16) || memcmp(image+OUR_NUMBER,nothing,16)) { printf("2K23 time: no place for our numbers, ropes and cloth keep those of the game\n"); return; }
    memcpy(image+OUR_NUMBER,&rate.number,4); memcpy(image+OUR_RATE,&rate.rate,4);
    for (unsigned i=0;i<sizeof(readers)/sizeof(*readers);++i) {
        unsigned char wanted[8], bytes[8];
        const int32_t old=(int32_t)(readers[i].from-readers[i].at-readers[i].size), distance=(int32_t)(readers[i].to-readers[i].at-readers[i].size);
        memcpy(wanted,readers[i].op,4); memcpy(wanted+readers[i].op_size,&old,4);
        memcpy(bytes,wanted,8); memcpy(bytes+readers[i].op_size,&distance,4);
        printf("2K23 time: %s %s\n",readers[i].what,same(readers[i].at,wanted,readers[i].size) &&
               guest_cpu_patch((uintptr_t)image+readers[i].at,bytes,readers[i].size) ? "follow the clock" : "keep the clock of the game");
    }
}
static int step_known;
static void print_code(const char *name, uint64_t from, uint64_t to) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (uint64_t row=from;row<to && row+192<=code_size;row+=192) {
        char text[257];
        for (int i=0;i<64;++i) {
            const unsigned char *b=image+row+i*3; const unsigned v=(unsigned)b[0]<<16 | (unsigned)b[1]<<8 | b[2];
            for (int k=0;k<4;++k) text[i*4+k]=digits[v>>(18-6*k) & 63];
        }
        text[256]=0;
        printf("%s %llx:%s\n",name,(unsigned long long)row,text);
    }
}
/* Where else the game counts time: every place that uses the frame rate (these with their code also in the copied log) or the
 * time of the last picture, and those that compute with 1/60, 1/30, 60 or 30. */
static void list_clock_users(void) {
    static const float constants[]={1/60.0f, 1/30.0f, 60, 30};
    static const char *const names[]={"1/60","1/30","60","30"};
    enum { ROW=192, POOL_END=0x3980000 };
    const uint64_t end=code_size<CODE_END ? code_size : CODE_END;
    unsigned char *const printed=calloc(end/ROW/8+2,1);
    if (!printed) return;
    unsigned rates=0, times=0, users[4]={0}, rate_rows=0, rows=0;
    for (int pass=0;pass<2;++pass) for (uint64_t at=6;at+8<=end;++at) { /* the frame rate first */
        if ((image[at-1] & 0xc7)!=0x05) continue; /* an address relative to the next instruction */
        int32_t distance; memcpy(&distance,image+at,4);
        const unsigned op=image[at-2];
        int is_rate=0, is_time=0, found=-1;
        for (int more=0;more<=4;more+=more<2 ? 1 : 2) { /* bytes behind the address: a constant */
            const int64_t place=(int64_t)at+4+more+distance;
            if (!is_rate && place>=0x511b3d0 && place<0x511b3f8 && !(place & 3)) is_rate=(int)place;
            else if (!more && (place==0x4fa2e10 || place==0x3f9edb8)) is_time=(int)place;
        }
        if (!pass) {
            if (!is_rate) continue;
            ++rates;
            printf("Clock users: 0x%llx op %02x %02x uses 0x%x\n",(unsigned long long)(at-2),op,image[at-1],(unsigned)is_rate);
        } else {
            if (is_rate) continue;
            const int64_t place=(int64_t)at+4+distance;
            const int sse=op==0x10 || op==0x2e || op==0x2f || op==0x58 || op==0x59 || (op>=0x5c && op<=0x5f);
            if (is_time) { ++times; printf("Clock user: 0x%llx op %02x uses 0x%x\n",(unsigned long long)(at-2),op,(unsigned)is_time); }
            else if (sse && (image[at-4]==0xc5 || image[at-5]==0xc4) && place>=CODE_END && place<POOL_END && !(place & 3)) {
                float v; memcpy(&v,image+place,4);
                for (int i=0;i<4;++i) if (v==constants[i]) found=i;
                if (found>=0 && ++users[found]<=1500) printf("Clock number: 0x%llx op %02x %s\n",(unsigned long long)(at-2),op,names[found]);
            }
            /* The code around: for the time, and for the numbers where they limit or compare. */
            if (!is_time && (found<0 || !(op==0x2e || op==0x2f || op==0x5d || op==0x5f))) continue;
        }
        const uint64_t from=(at>ROW ? at-ROW : 0)/ROW, to=(at+(pass ? 320 : ROW))/ROW;
        for (uint64_t row=from;row<=to && (row+1)*ROW<=end;++row) {
            if (printed[row/8]>>(row%8) & 1 || (pass ? rows>=1500 : rate_rows>=150)) continue;
            printed[row/8]|=(unsigned char)(1u<<(row%8));
            if (pass) ++rows; else ++rate_rows;
            print_code(!pass && rate_rows<=50 ? "TIME CODE64" : "CODE64",row*ROW,row*ROW+1);
        }
    }
    free(printed);
    printf("Clock users: %u of the frame rate, %u of the time; numbers: %u times 1/60, %u times 1/30, %u times 60, %u times 30\n",
           rates,times,users[0],users[1],users[2],users[3]);
}
static void follow_the_clock(void) {
    const char *wanted=getenv("GOW3_REAL_TIME");
    step_known=same(LOOP,loop_bytes,sizeof(loop_bytes));
    if (!step_known) { printf("2K23 time: another version of the game, it keeps its own clock\n"); return; }
    list_clock_users(); /* before anything is changed */
    if (wanted && *wanted=='0') { printf("2K23 time: off\n"); return; }
    const int installed=guest_cpu_hook((uintptr_t)image+LOOP,LOOP_NEXT-LOOP,loop_hook);
    printf("2K23 time: in a match the physics follow the clock from 20 pictures per second on: %s\n",installed ? "installed" : "not installed");
    if (installed) redirect_readers();
}
void runtime_wwe2k23_status(void) {
    if (!step_known) return;
    static unsigned loops_before, steps_before;
    float measured; uint32_t raw[10];
    memcpy(&measured,image+0x4fa2e10,4); memcpy(raw,image+0x511b3d0,sizeof(raw));
    const FrameRate rate=read_rate();
    const unsigned now=atomic_load(&loops), steps=atomic_load(&loop_steps);
    int number; float ours; memcpy(&number,image+OUR_NUMBER,4); memcpy(&ours,image+OUR_RATE,4);
    printf("Status: %s; the game measured %.1f ms for the last picture; its frame rate is %d, step %.1f ms, %.1f; ropes %d, cloth %.1f; %u steps for %u pictures; raw",
           atomic_load(&in_match) ? "a match" : "no match",(double)measured*1000,rate.number,(double)rate.step*1000,(double)rate.rate,
           number,(double)ours,steps-steps_before,now-loops_before);
    for (int i=0;i<10;++i) printf(" %x",raw[i]);
    printf("\n");
    loops_before=now; steps_before=steps;
}
void runtime_wwe2k23_install(unsigned char *base, uint64_t size) {
    if (image || size<CHECK+sizeof(site_bytes) || memcmp(base+CHECK,site_bytes,sizeof(site_bytes))) return;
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
}
