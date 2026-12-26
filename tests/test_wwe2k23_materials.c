/* Wrestlers with damaged files (src/runtime_wwe2k23.c): a healthy model takes their place, and materials that know the names
 * of its parts come with it. The models, materials and objects here are made up in the shape the game's reader expects. */
#include "../src/runtime_wwe2k23.c"
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <sys/mman.h>
#include <unistd.h>
static GuestHook unused; static char folder[]="/tmp/2k23-materials-XXXXXX";
int guest_cpu_hook(uintptr_t address, size_t size, GuestHook hook) { (void)address; (void)size; unused=hook; return 1; }
int guest_cpu_ahead(void) { return 0; }
int guest_cpu_patch(uintptr_t address, const void *bytes, size_t size) { (void)address; (void)bytes; (void)size; return 1; }
uint64_t gow3gpu_draw_count(void) { return 0; }
unsigned gow3gpu_frame_limit(void) { return 30; }
void gow3gpu_cap_frame_rate(unsigned fps) { (void)fps; }
int gow3gpu_renderer_at_30(void) { return 0; }
void runtime_file_totals(uint64_t *count, uint64_t *bytes) { *count=*bytes=0; }
unsigned runtime_cond_wake_all(void) { return 0; }
void runtime_print_code(uint64_t from, uint64_t to) { (void)from; (void)to; }
unsigned runtime_pad_press_count(void) { return 0; }
void runtime_allow_null(void) {}
const char *runtime_file_user_dir(void) { return folder; }
void *runtime_low_map(size_t size, int prot) {
    (void)prot; void *p=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    return p==MAP_FAILED ? NULL : p;
}

typedef struct { uint64_t q[20]; } Request;
static struct { uint32_t type, one; uint64_t reader; } model_type={FOURCC('M','D','L','!'),1,0x1234}, materials_type={FOURCC('M','T','L','s'),1,0x5678};
static Request request(uint64_t key, void *data, uint32_t size, void *type) {
    Request r={{0}}; r.q[0]=key;
    memcpy((char *)&r+REQUEST_DATA,&data,8); memcpy((char *)&r+REQUEST_SIZE,&size,4); memcpy((char *)&r+REQUEST_TYPE,&type,8);
    return r;
}
static uint32_t put(unsigned char *d, uint32_t at, uint32_t v) { memcpy(d+at,&v,4); return at+4; }
static uint32_t chunk(unsigned char *d, uint32_t at, uint32_t letters, const void *bytes, uint32_t size) {
    at=put(d,at,letters); at=put(d,at,size); memcpy(d+at,bytes,size); return at+size;
}
/* A model with a wrestler's bones and these parts. */
static uint32_t make_model(unsigned char *d, const char *const *parts, int count, uint32_t pad) {
    static const char *const bones[]={"vector","J_Hips","J_Spine1","J_Chest","J_Neck","J_Head"};
    unsigned char text[2000]; uint32_t t=put(text,0,(uint32_t)(6+count)), at=4+4u*(uint32_t)(6+count);
    for (int i=0;i<6+count;++i) {
        const char *name=i<6 ? bones[i] : parts[i-6];
        t=put(text,t,at-(4+4u*(uint32_t)(6+count))); strcpy((char *)text+at,name); at+=(uint32_t)strlen(name)+1;
    }
    while (at&3) text[at++]=0;
    memset(d,0,0x24); memcpy(d,"MDL!",4);
    const uint32_t bone[2]={0x3f800000,200};
    uint32_t n=chunk(d,0x24,FOURCC('T','E','X','T'),text,at);
    n=chunk(d,n,FOURCC('B','O','N','E'),bone,8);
    n=put(d,n,FOURCC('X','X','X','X')); n=put(d,n,pad); memset(d+n,7,pad); n+=pad;
    n=put(d,n,FOURCC('E','N','D','!')); return put(d,n,0);
}
static uint32_t make_materials(unsigned char *d, const char *const *parts, int count) {
    uint32_t n=put(d,0,FOURCC('M','T','L','s')); n=put(d,n,5);
    for (int i=0;i<count;++i) {
        n=put(d,n,FOURCC('M','E','S','H')); n=put(d,n,(uint32_t)strlen(parts[i]));
        strcpy((char *)d+n,parts[i]); n+=(uint32_t)strlen(parts[i])+1; while (n&3) d[n++]=0;
        n=put(d,n,0xffffffffu);
    }
    return put(d,n,FOURCC('E','N','D','!'));
}
/* The model object of the game. */
typedef struct { _Alignas(16) unsigned char object[0x200], parts[16][PART_BYTES]; const char *names[16]; } Object;
static void make_object(Object *o, uint64_t key, const char *const *parts, int count) {
    memset(o,0,sizeof(*o)); memcpy(o->object+MODEL_KEY,&key,8); memcpy(o->object+MODEL_PART_COUNT,&count,4);
    void *p=o->parts; memcpy(o->object+MODEL_PARTS,&p,8);
    for (int i=0;i<count;++i) { o->names[i]=parts[i]; memcpy(o->parts[i]+PART_NAME,&parts[i],8); }
}
/* Resources of a type without letters, before and after others were damaged. */
static void random_bytes(unsigned char *d, uint32_t size, uint32_t seed) {
    for (uint32_t i=0;i<size;++i) { seed^=seed<<13; seed^=seed>>17; seed^=seed<<5; d[i]=(unsigned char)(seed>>11); }
}
static int taken(uint32_t letters, const unsigned char *data, uint32_t size) {
    static struct { uint32_t type, one; uint64_t reader; } type; type.type=letters; type.one=1; type.reader=0x9abc;
    static unsigned char copy[4096]; memcpy(copy,data,size);
    Request r=request(0x31,copy,size,&type); GuestRegs regs={0}; uint64_t room[8]={0};
    regs.gpr[GUEST_R12]=(uintptr_t)&r; regs.gpr[GUEST_RSP]=(uintptr_t)&room[8];
    reader_hook(&regs);
    return regs.rip==type.reader;
}
static void noise(void) {
    unsigned char d[4096]; unsigned missed=0;
    for (uint32_t seed=1;seed<=4000;++seed) { random_bytes(d,256,seed*2654435761u); missed+=!is_noise(d,256); missed+=!is_noise(d,64); }
    assert(missed<=16);
    /* Healthy starts: small numbers, floats, half floats, text, the header of a compressed stream. */
    for (int i=0;i<256;++i) d[i]=(unsigned char)(i%4 ? 0 : i);
    assert(!is_noise(d,256) && !is_noise(d,64));
    for (int i=0;i<64;++i) { const float f=sinf((float)i*1.7f)*3; memcpy(d+4*i,&f,4); }
    assert(!is_noise(d,256));
    for (int i=0;i<256;++i) d[i]=(unsigned char)(32+i*37%90);
    assert(!is_noise(d,256) && !is_noise(d,64) && !is_noise(d,40));
    const uint32_t odd=FOURCC('O','D','D','1'), plain=FOURCC('P','L','N','1');
    unsigned char noisy[1024], header[1024]={3,0,0,0,40}; random_bytes(noisy,sizeof(noisy),77);
    assert(!atomic_load(&skipped));
    for (int i=0;i<3;++i) assert(taken(odd,noisy,1024));   /* nothing is wrong: this type is like that */
    for (int i=0;i<3;++i) assert(taken(plain,header,1024));
    atomic_store(&skipped,1);
    assert(taken(odd,noisy,1024) && taken(plain,header,1024) && !taken(plain,noisy,1024) && !taken(plain,noisy,64));
    assert(!taken(FOURCC('N','E','W','1'),noisy,1024));    /* first seen on a phone with damaged files */
    memcpy(noisy,&plain,4); assert(taken(plain,noisy,1024)); /* its letters are there: packed by the game */
    atomic_store(&skipped,0); atomic_store(&failed_count,0); memset((void *)failed,0,sizeof(failed));
}
static uint64_t stack[64];
static GuestRegs read_one(Request *r, int damaged) { /* reader_hook as after the unpacking */
    GuestRegs regs={0}; regs.gpr[GUEST_R12]=(uintptr_t)r; regs.gpr[GUEST_RSP]=(uintptr_t)&stack[60];
    unpack_failed=damaged ? (uintptr_t)r : 0;
    reader_hook(&regs); return regs;
}
static uint64_t materials_for(Object *o, Request *r) { /* what the game's function gets */
    GuestRegs regs={0}; regs.gpr[GUEST_RDI]=(uintptr_t)o->object; regs.gpr[GUEST_RSI]=(uintptr_t)r; regs.gpr[GUEST_RSP]=(uintptr_t)&stack[60];
    set_materials_hook(&regs); return regs.gpr[GUEST_RSI];
}
static void second(Object *o) {
    GuestRegs regs={0}; regs.gpr[GUEST_RDI]=(uintptr_t)o->object; regs.gpr[GUEST_RSP]=(uintptr_t)&stack[60];
    set_second_hook(&regs);
}
static const unsigned char *data_of(uint64_t r) { const unsigned char *d; memcpy(&d,(void *)(uintptr_t)(r+REQUEST_DATA),8); return d; }
static int names_are(Object *o, const char *const *names, int count) {
    for (int i=0;i<count;++i) if (strcmp(part_name(o->parts[i]),names[i])) return 0;
    return 1;
}

int main(int argc, char **argv) {
    static unsigned char image_bytes[16]; image=image_bytes;
    if (argc==1) noise();
    static const char *const healthy[]={"mesh_Body","mesh_Head","mesh_Boots"}, *const others[]={"mesh_body","mesh_wings"}, *const chair[]={"chair"};
    static unsigned char model[70000], bad[70000], chair_materials[400], good_materials[400], broken[400];
    const uint32_t size=make_model(model,healthy,3,60000), chairs=make_materials(chair_materials,chair,1), goods=make_materials(good_materials,healthy,3);
    memset(bad,0x5a,sizeof(bad)); memset(broken,0x33,sizeof(broken));
    Object o;
    if (argc>1) { /* the next start: the model and its materials come from the file */
        strcpy(folder,argv[1]);
        Request r=request(0x55,bad,65000,&model_type); assert(read_one(&r,1).rip==model_type.reader);
        assert(standin_count==1 && standins[0].material_size==goods && standins[0].known==3);
        Request m=request(0x56,broken,300,&materials_type); read_one(&m,1);
        make_object(&o,0,healthy,3);
        assert(!memcmp(data_of(materials_for(&o,&m)),good_materials,goods));
        return 0;
    }
    assert(mkdtemp(folder));
    assert(has_name((const unsigned char *)"\0\0MESH_BODY\0",12,"mesh_body") && !has_name((const unsigned char *)"mesh_body2",10,"mesh_body"));
    /* Nothing healthy yet: left out, no materials. */
    Request r=request(0x55,bad,65000,&model_type), m=request(0x56,broken,300,&materials_type);
    read_one(&m,1); make_object(&o,0x55,healthy,3);
    assert(!materials_for(&o,&m));
    /* A chair's materials, then a healthy wrestler whose materials come first or last. */
    Request c=request(1,chair_materials,chairs,&materials_type); read_one(&c,0); read_one(&c,0); assert(pool_count==1);
    Request h=request(0x77,model,size,&model_type); read_one(&h,0); assert(standin_count==1 && !standins[0].materials);
    Request hm=request(0x78,good_materials,goods,&materials_type); read_one(&hm,0);
    assert(pool_count==2 && standins[0].known==3 && standins[0].material_size==goods);
    /* The healthy one keeps its own request. */
    make_object(&o,0,healthy,3); assert(materials_for(&o,&hm)==(uintptr_t)&hm && !renamed_count);
    /* The damaged one is read from the stand-in; the object of the game has another key than its request. */
    assert(read_one(&r,1).rip==model_type.reader);
    make_object(&o,0x999,healthy,3); assert(!memcmp(data_of(materials_for(&o,&m)),good_materials,goods) && !renamed_count);
    make_object(&o,0x999,healthy,3); assert(!memcmp(data_of(materials_for(&o,NULL)),good_materials,goods)); /* none at all */
    make_object(&o,0x999,healthy,3); assert(!memcmp(data_of(materials_for(&o,&c)),good_materials,goods));   /* of something else */
    /* Another model without materials is none of ours. */
    make_object(&o,0x999,chair,1); assert(!materials_for(&o,NULL));
    /* His own model is well, only the materials are damaged: a part they do not know gets those of another part, and has its own
     * name again afterwards. */
    make_object(&o,0x5,others,2); const uint64_t got=materials_for(&o,&m);
    assert(!memcmp(data_of(got),good_materials,goods) && request_size(got)==goods);
    assert(names_are(&o,(const char *const[]){"mesh_body","mesh_body"},2));
    second(&o); assert(names_are(&o,others,2) && !renamed_count);
    /* No part known: the first shared name of the stand-in and its materials. */
    static const char *const strange[]={"wings","tail"};
    make_object(&o,0x5,strange,2); assert(!memcmp(data_of(materials_for(&o,&m)),good_materials,goods));
    assert(names_are(&o,(const char *const[]){"mesh_Body","mesh_Body"},2)); second(&o); assert(names_are(&o,strange,2));
    /* Many others: the ones that somebody got stay, the rest makes room. */
    for (int i=0;i<400;++i) {
        char name[32]; snprintf(name,sizeof(name),"thing_%d",i); const char *const one[]={name};
        unsigned char d[200]; const uint32_t n=make_materials(d,one,1); Request q=request(1000+(uint64_t)i,d,n,&materials_type); read_one(&q,0);
    }
    assert(pool_count==POOL);
    make_object(&o,0x999,healthy,3); assert(!memcmp(data_of(materials_for(&o,&m)),good_materials,goods));
    char command[900]; snprintf(command,sizeof(command),"%s %s",argv[0],folder);
    assert(!system(command));
    snprintf(command,sizeof(command),"%s/standin0.bin",folder); unlink(command); rmdir(folder);
    puts("2K23 materials: OK");
    return 0;
}
