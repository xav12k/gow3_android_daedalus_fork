/* libSceAudio3d on top of the AudioOut implementation. A port mixes one bed (2, 6 or 8 channels)
 * and any number of mono objects into stereo float frames of `granularity` samples. Advance closes
 * a frame, Push plays one when the queue is full and so sets the pace of the caller, like the
 * hardware. Object positions are not used: every object is heard from the middle.
 * Checks and queue behaviour follow shadPS4 (GPL-2.0-or-later, core/libraries/audio3d). */
#define _GNU_SOURCE
#include "runtime.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PORTS 4
#define OBJECTS 512
#define MAX_FRAMES 2048
#define MAX_DEPTH 64
#define INVALID_ID 0xffffffffu
#define ERR_INVALID_PORT ((int32_t)0x80EA0002)
#define ERR_INVALID_OBJECT ((int32_t)0x80EA0003)
#define ERR_INVALID_PARAMETER ((int32_t)0x80EA0004)
#define ERR_OUT_OF_MEMORY ((int32_t)0x80EA0005)
#define ERR_OUT_OF_RESOURCES ((int32_t)0x80EA0006)
#define ERR_NOT_READY ((int32_t)0x80EA0007)
#define ERR_NOT_SUPPORTED ((int32_t)0x80EA0008)
enum { NO_ADVANCE, ADVANCE_NO_PUSH, ADVANCE_AND_PUSH };
enum { ATTRIBUTE_PCM=1, ATTRIBUTE_GAIN=5, ATTRIBUTE_RESET=7 };

typedef struct { uint64_t size; uint32_t granularity, rate, max_objects, depth, mode, pad, beds, pad2; } OpenParameters;
_Static_assert(sizeof(OpenParameters)==0x28,"Audio3d open parameters layout");
typedef struct { uint32_t id, pad; const void *value; uint64_t size; } Attribute;
_Static_assert(sizeof(Attribute)==24,"Audio3d attribute layout");
typedef struct { uint32_t format; uint32_t pad; const void *samples; uint32_t count, pad2; } Pcm;
_Static_assert(sizeof(Pcm)==24,"Audio3d PCM layout");
typedef struct { int used; float gain; } Object;
typedef struct {
    int used; uint32_t granularity, max_objects, objects_used, depth, mode;
    int32_t output;                 /* AudioOut handle, opened with the first frame */
    float mix[MAX_FRAMES*2];        /* the frame being built */
    float *queue;                   /* depth frames, ring */
    uint32_t head, count;
    Object objects[OBJECTS];
} Port;

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static Port *ports[PORTS];
static int initialized;
static size_t frames_out;

typedef ABI int32_t (*OpenFn)(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t);
typedef ABI int32_t (*OutputFn)(int32_t, const void *);
typedef ABI int32_t (*CloseFn)(int32_t);
typedef ABI int32_t (*InitFn)(void);
/* The table of runtime_audio is searched by import name. */
#define OUT_INIT "JfEPXVxhFqA#libSceAudioOut"
#define OUT_OPEN "ekNvsT22rsY#libSceAudioOut"
#define OUT_CLOSE "s1--uE9mBFw#libSceAudioOut"
#define OUT_OUTPUT "QOQtbeDqsT4#libSceAudioOut"
#define OUT_OUTPUTS "w3PdaSTSwGE#libSceAudioOut"
static void *audio_function(const char *nid) { return (void *)runtime_audio_resolve(nid); }

static Port *port_of(uint32_t id) { return id<PORTS && ports[id] && ports[id]->used ? ports[id] : NULL; }

static ABI int32_t a3d_initialize(int64_t reserved) {
    if (reserved) return ERR_INVALID_PARAMETER;
    pthread_mutex_lock(&lock);
    int32_t r=initialized ? ERR_NOT_READY : 0;
    initialized=1;
    pthread_mutex_unlock(&lock);
    ((InitFn)audio_function(OUT_INIT))();
    return r;
}
static ABI int32_t a3d_default_parameters(OpenParameters *p) {
    if (!p) return 0;
    /* The first 0x20 bytes: older games pass a structure without the bed count. */
    const OpenParameters v={0x20,256,0,512,2,ADVANCE_AND_PUSH,0,0,0};
    memcpy(p,&v,0x20);
    return 0;
}
static ABI int32_t a3d_port_open(int32_t user, const OpenParameters *in, uint32_t *id) {
    if (id) *id=INVALID_ID;
    if (user!=0xff || !in || !id) return ERR_INVALID_PARAMETER;
    uint32_t max_objects=OBJECTS, depth=2, mode=NO_ADVANCE;
    uint64_t size=in->size & ~7ull;
    if (size!=0x10 && size!=0x18 && size!=0x20 && size!=0x28) return ERR_INVALID_PARAMETER;
    if (size>=0x18) { max_objects=in->max_objects; depth=in->depth; mode=ADVANCE_NO_PUSH; }
    if (size>=0x20) mode=in->mode;
    if (in->rate || in->granularity<256 || (in->granularity & 255) || in->granularity>MAX_FRAMES ||
        !max_objects || !depth || depth>MAX_DEPTH || mode>ADVANCE_AND_PUSH) return ERR_INVALID_PARAMETER;
    pthread_mutex_lock(&lock);
    int32_t r=ERR_OUT_OF_RESOURCES;
    if (!initialized) r=ERR_NOT_READY;
    else for (uint32_t i=0;i<PORTS;++i) {
        if (ports[i] && ports[i]->used) continue;
        if (!ports[i]) ports[i]=malloc(sizeof(Port));
        float *queue=calloc((size_t)depth*in->granularity*2,sizeof(float));
        if (!ports[i] || !queue) { free(queue); r=ERR_OUT_OF_MEMORY; break; }
        Port *p=ports[i];
        memset(p,0,sizeof(*p));
        p->used=1; p->granularity=in->granularity; p->depth=depth; p->mode=mode; p->queue=queue; p->output=-1;
        p->max_objects=max_objects<OBJECTS ? max_objects : OBJECTS;
        *id=i; r=0;
        printf("Runtime: 3D audio port %u opened (%u frames, %u objects, queue %u, mode %u)\n",i,p->granularity,p->max_objects,depth,mode);
        break;
    }
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t a3d_port_close(uint32_t id) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t output=-1;
    if (p) { output=p->output; p->used=0; free(p->queue); p->queue=NULL; }
    pthread_mutex_unlock(&lock);
    if (output>=0) ((CloseFn)audio_function(OUT_CLOSE))(output);
    return p ? 0 : ERR_INVALID_PORT;
}
static ABI int32_t a3d_terminate(void) {
    for (uint32_t i=0;i<PORTS;++i) a3d_port_close(i);
    pthread_mutex_lock(&lock);
    int32_t r=initialized ? 0 : ERR_NOT_READY;
    initialized=0;
    pthread_mutex_unlock(&lock);
    return r;
}
static float sample(const void *data, uint32_t format, size_t i) {
    if (format) { float v; memcpy(&v,(const char *)data+i*4,4); return v; }
    int16_t v; memcpy(&v,(const char *)data+i*2,2); return (float)v/32768.0f;
}
/* Adds PCM to the frame being built. Channel order: L R C LFE, then pairs of surrounds. */
static void mix_in(Port *p, const void *data, uint32_t format, uint32_t channels, uint32_t count, float gain) {
    if (count>p->granularity) count=p->granularity;
    for (uint32_t f=0;f<count;++f) {
        size_t at=(size_t)f*channels;
        float l=sample(data,format,at), r=channels>1 ? sample(data,format,at+1) : l;
        if (channels>=6) {
            float c=0.7071f*sample(data,format,at+2);
            l+=c+0.5f*sample(data,format,at+4); r+=c+0.5f*sample(data,format,at+5);
            if (channels>=8) { l+=0.5f*sample(data,format,at+6); r+=0.5f*sample(data,format,at+7); }
        }
        p->mix[f*2]+=l*gain; p->mix[f*2+1]+=r*gain;
    }
}
static ABI int32_t a3d_bed_write(uint32_t id, uint32_t channels, uint32_t format, const void *data, uint32_t count) {
    if ((channels!=2 && channels!=6 && channels!=8) || format>1 || !data || !count) return ERR_INVALID_PARAMETER;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    if (p) mix_in(p,data,format,channels,count,1.0f);
    pthread_mutex_unlock(&lock);
    return p ? 0 : ERR_INVALID_PORT;
}
static ABI int32_t a3d_object_reserve(uint32_t id, uint32_t *object) {
    if (!object) return ERR_INVALID_PARAMETER;
    *object=INVALID_ID;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=p ? ERR_OUT_OF_RESOURCES : ERR_INVALID_PORT;
    if (p) for (uint32_t i=0;i<p->max_objects;++i) if (!p->objects[i].used) {
        p->objects[i]=(Object){1,0.0f}; ++p->objects_used; *object=i+1; r=0; break;
    }
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t a3d_object_unreserve(uint32_t id, uint32_t object) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=!p ? ERR_INVALID_PORT : object-1>=OBJECTS || !p->objects[object-1].used ? ERR_INVALID_OBJECT : 0;
    if (!r) { p->objects[object-1].used=0; --p->objects_used; }
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t a3d_object_attributes(uint32_t id, uint32_t object, uint64_t count, const Attribute *a) {
    if (!count || count>64 || !a) return ERR_INVALID_PARAMETER;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=!p ? ERR_INVALID_PORT : object-1>=OBJECTS || !p->objects[object-1].used ? ERR_INVALID_OBJECT : 0;
    if (!r) {
        Object *o=&p->objects[object-1];
        /* The gain of this call counts for its samples, whatever the order of the array. */
        for (uint64_t i=0;i<count;++i) {
            if (a[i].id==ATTRIBUTE_RESET) o->gain=0.0f;
            else if (a[i].id==ATTRIBUTE_GAIN && a[i].value && a[i].size>=4) memcpy(&o->gain,a[i].value,4);
        }
        for (uint64_t i=0;i<count;++i) if (a[i].id==ATTRIBUTE_PCM && a[i].value && a[i].size>=0x14) {
            Pcm pcm={0};
            memcpy(&pcm,a[i].value,0x14);
            if (pcm.format>1 || !pcm.samples) r=ERR_INVALID_PARAMETER;
            else if (o->gain!=0.0f) mix_in(p,pcm.samples,pcm.format,1,pcm.count,o->gain);
        }
    }
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t a3d_object_attribute(uint32_t id, uint32_t object, uint32_t attribute, const void *value, uint64_t size) {
    const Attribute a={attribute,0,value,size};
    return a3d_object_attributes(id,object,1,&a);
}
/* Plays the oldest frame; waits for the AudioOut period. */
static int32_t play_one(uint32_t id) {
    static __thread float frame[MAX_FRAMES*2];
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    if (!p || !p->count) { pthread_mutex_unlock(&lock); return p ? 0 : ERR_INVALID_PORT; }
    size_t samples=(size_t)p->granularity*2;
    for (size_t i=0;i<samples;++i) {
        float v=p->queue[p->head*samples+i];
        frame[i]=v>1.0f ? 1.0f : v<-1.0f ? -1.0f : v;
    }
    p->head=(p->head+1)%p->depth; --p->count;
    if (p->output<0) p->output=((OpenFn)audio_function(OUT_OPEN))(0xff,126,0,p->granularity,48000,4);
    int32_t output=p->output;
    ++frames_out;
    pthread_mutex_unlock(&lock);
    if (output<0) return output;
    int32_t r=((OutputFn)audio_function(OUT_OUTPUT))(output,frame);
    return r<0 ? r : 0;
}
static ABI int32_t a3d_port_advance(uint32_t id) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=!p ? ERR_INVALID_PORT : p->mode==NO_ADVANCE ? ERR_NOT_SUPPORTED : p->count>=p->depth ? ERR_NOT_READY : 0;
    int play=0;
    if (!r) {
        size_t samples=(size_t)p->granularity*2;
        memcpy(p->queue+((p->head+p->count)%p->depth)*samples,p->mix,samples*sizeof(float));
        memset(p->mix,0,samples*sizeof(float));
        ++p->count;
        play=p->mode==ADVANCE_NO_PUSH && p->count==p->depth;
    }
    pthread_mutex_unlock(&lock);
    return play ? play_one(id) : r;
}
static ABI int32_t a3d_port_push(uint32_t id, uint32_t blocking) {
    (void)blocking;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=!p ? ERR_INVALID_PORT : p->mode!=ADVANCE_AND_PUSH ? ERR_NOT_SUPPORTED : 0;
    int full=!r && p->count>=p->depth;
    pthread_mutex_unlock(&lock);
    return full ? play_one(id) : r;
}
static ABI int32_t a3d_port_flush(uint32_t id) {
    for (;;) {
        pthread_mutex_lock(&lock);
        Port *p=port_of(id);
        uint32_t count=p ? p->count : 0;
        pthread_mutex_unlock(&lock);
        if (!p) return ERR_INVALID_PORT;
        if (!count) return 0;
        int32_t r=play_one(id);
        if (r<0) return r;
    }
}
static ABI int32_t a3d_queue_level(uint32_t id, uint32_t *level, uint32_t *available) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=!p ? ERR_INVALID_PORT : !level && !available ? ERR_INVALID_PARAMETER : 0;
    if (!r && level) *level=p->count;
    if (!r && available) *available=p->depth-p->count;
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t a3d_port_attribute(uint32_t id, uint32_t attribute, const void *value, uint64_t size) {
    (void)attribute; (void)size;
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    pthread_mutex_unlock(&lock);
    return !p ? ERR_INVALID_PORT : !value ? ERR_INVALID_PARAMETER : 0;
}
static ABI int32_t a3d_attributes_supported(uint32_t id, uint32_t *list, uint32_t *count) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    pthread_mutex_unlock(&lock);
    if (!p) return ERR_INVALID_PORT;
    if (!count) return ERR_INVALID_PARAMETER;
    static const uint32_t supported[]={ATTRIBUTE_PCM,2,3,4,ATTRIBUTE_GAIN,6,ATTRIBUTE_RESET};
    const uint32_t all=sizeof(supported)/sizeof(*supported);
    if (list) { if (*count>all) *count=all; memcpy(list,supported,*count*sizeof(*list)); }
    else *count=all;
    return 0;
}
/* Extra AudioOut ports of a 3D port are ordinary ones here. */
static ABI int32_t a3d_out_open(uint32_t id, int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t freq, uint32_t param) {
    pthread_mutex_lock(&lock);
    Port *p=port_of(id);
    int32_t r=!p ? ERR_INVALID_PORT : length!=p->granularity ? ERR_INVALID_PARAMETER : 0;
    pthread_mutex_unlock(&lock);
    return r ? r : ((OpenFn)audio_function(OUT_OPEN))(user,type,index,length,freq,param);
}

static const RuntimeExport exports[]={
    {"sceAudio3dInitialize",a3d_initialize}, {"sceAudio3dTerminate",a3d_terminate},
    {"sceAudio3dGetDefaultOpenParameters",a3d_default_parameters},
    {"sceAudio3dPortOpen",a3d_port_open}, {"sceAudio3dPortClose",a3d_port_close},
    {"sceAudio3dPortAdvance",a3d_port_advance}, {"sceAudio3dPortPush",a3d_port_push},
    {"sceAudio3dPortFlush",a3d_port_flush}, {"sceAudio3dPortGetQueueLevel",a3d_queue_level},
    {"sceAudio3dPortSetAttribute",a3d_port_attribute},
    {"sceAudio3dPortGetAttributesSupported",a3d_attributes_supported},
    {"sceAudio3dBedWrite",a3d_bed_write}, {"sceAudio3dBedWrite2",a3d_bed_write},
    {"sceAudio3dObjectReserve",a3d_object_reserve}, {"sceAudio3dObjectUnreserve",a3d_object_unreserve},
    {"sceAudio3dObjectSetAttribute",a3d_object_attribute}, {"sceAudio3dObjectSetAttributes",a3d_object_attributes},
    {"sceAudio3dAudioOutOpen",a3d_out_open},
};
uintptr_t runtime_audio3d_resolve(const char *name) {
    static const char *const same[][2]={
        {"sceAudio3dAudioOutClose",OUT_CLOSE}, {"sceAudio3dAudioOutOutput",OUT_OUTPUT},
        {"sceAudio3dAudioOutOutputs",OUT_OUTPUTS},
    };
    const char *symbol=runtime_symbol(name);
    for (size_t i=0;symbol && i<sizeof(same)/sizeof(*same);++i) if (!strcmp(symbol,same[i][0])) return runtime_audio_resolve(same[i][1]);
    return RUNTIME_LOOKUP(exports,name);
}
void runtime_audio3d_report(void) { if (frames_out) printf("Runtime: 3D audio frames played=%zu\n",frames_out); }
