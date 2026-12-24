/* libScePngDec, libScePngEnc, libSceJpegDec and libSceJpegEnc with stb_image and stb_image_write
 * (public domain, third_party/stb). Parameter layouts, checks and result codes follow shadPS4
 * (GPL-2.0-or-later, core/libraries/libpng and core/libraries/jpeg). */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#include "../third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "../third_party/stb/stb_image_write.h"
#pragma GCC diagnostic pop

/* Error codes: base | reason. */
#define PNG_DEC(n) ((int32_t)(0x80690000u|(n)))
#define PNG_ENC(n) ((int32_t)(0x80690100u|(n)))
#define JPG_DEC(n) ((int32_t)(0x80650000u|(n)))
#define JPG_ENC(n) ((int32_t)(0x80650100u|(n)))
enum { BAD_ADDRESS=1, BAD_SIZE=2, BAD_PARAM=3, BAD_HANDLE=4, BAD_DATA=0x10, OVERFLOW_OR_DECODE=0x12, ENC_OVERFLOW=0x10 };
#define WORK_SIZE 0x800
#define MAX_PIXELS (1u<<28)

/* A codec object is a mark in the memory the game provides. */
typedef struct { uint64_t kind; void *self; uint32_t max_width; } Codec;
static void *codec_new(uint64_t kind, void *memory, uint32_t max_width) {
    Codec *c=(Codec *)(((uintptr_t)memory+31) & ~(uintptr_t)31);
    c->kind=kind; c->self=c; c->max_width=max_width;
    return c;
}
static Codec *codec_of(uint64_t kind, void *handle) {
    Codec *c=handle;
    return c && !((uintptr_t)c & 31) && c->kind==kind && c->self==c ? c : NULL;
}
#define KIND_PNG_DEC UINT64_C(0x5053345f504e4744)
#define KIND_PNG_ENC UINT64_C(0x5053345f504e4745)
#define KIND_JPG_DEC UINT64_C(0x5053345f4a504744)
#define KIND_JPG_ENC UINT64_C(0x5053345f4a504745)

static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
/* RGBA rows to the output, swapped for B8G8R8A8. */
static void put_rows(const unsigned char *rgba, uint32_t width, uint32_t height, uint32_t step, unsigned char *out, uint32_t pitch, int bgr) {
    for (uint32_t y=0;y<height;++y) {
        const unsigned char *s=rgba+(size_t)y*step*width*4;
        unsigned char *d=out+(size_t)y*pitch;
        if (!bgr) { memcpy(d,s,(size_t)width*4); continue; }
        for (uint32_t x=0;x<width;++x,s+=4,d+=4) { d[0]=s[2]; d[1]=s[1]; d[2]=s[0]; d[3]=s[3]; }
    }
}

/* ---- PNG decoder ---- */
typedef struct { uint32_t width, height; uint16_t color_space, bit_depth; uint32_t flags; } PngInfo;
typedef struct { const unsigned char *png; uint32_t size, reserved; } PngParse;
typedef struct { const unsigned char *png; unsigned char *image; uint32_t png_size, image_size; uint16_t format, alpha; uint32_t pitch; } PngDecode;
typedef struct { uint32_t size, attribute, max_width; } PngCreate;
static int32_t png_header(const unsigned char *p, uint32_t size, PngInfo *info) {
    static const unsigned char signature[8]={0x89,'P','N','G',13,10,26,10};
    if (size<33 || memcmp(p,signature,8) || memcmp(p+12,"IHDR",4)) return PNG_DEC(BAD_DATA);
    static const uint16_t spaces[7]={2,0,3,4,18,0,19}; /* PNG colour type to PS4 colour space */
    memset(info,0,sizeof(*info));
    info->width=be32(p+16); info->height=be32(p+20); info->bit_depth=p[24];
    info->color_space=p[25]<7 ? spaces[p[25]] : 0;
    if (!info->color_space || !info->width || !info->height) return PNG_DEC(BAD_DATA);
    if (p[28]) info->flags|=1; /* Adam7 */
    for (uint64_t at=8;at+12<=size;) { /* a tRNS chunk before the image data */
        const uint32_t length=be32(p+at);
        if (!memcmp(p+at+4,"tRNS",4)) info->flags|=2;
        if (!memcmp(p+at+4,"IDAT",4)) break;
        at+=12+(uint64_t)length;
    }
    return 0;
}
static ABI int32_t png_dec_memory(const PngCreate *p) {
    if (!p) return PNG_DEC(BAD_ADDRESS);
    if (p->attribute>1) return PNG_DEC(BAD_PARAM);
    return p->max_width-1>1000000 ? PNG_DEC(BAD_SIZE) : WORK_SIZE;
}
static ABI int32_t png_dec_create(const PngCreate *p, void *memory, uint32_t size, void **handle) {
    int32_t need=png_dec_memory(p);
    if (need<0) return need;
    if (!memory || !handle) return PNG_DEC(BAD_ADDRESS);
    if (size<(uint32_t)need) return PNG_DEC(BAD_SIZE);
    *handle=codec_new(KIND_PNG_DEC,memory,p->max_width); return 0;
}
static ABI int32_t png_dec_delete(void *handle) { Codec *c=codec_of(KIND_PNG_DEC,handle); if (!c) return PNG_DEC(BAD_HANDLE); c->self=NULL; return 0; }
static ABI int32_t png_dec_header(const PngParse *p, PngInfo *info) {
    if (!p) return PNG_DEC(BAD_PARAM);
    if (!p->png || !info) return PNG_DEC(BAD_ADDRESS);
    return png_header(p->png,p->size,info);
}
static ABI int32_t png_dec_decode(void *handle, const PngDecode *p, PngInfo *out) {
    if (!codec_of(KIND_PNG_DEC,handle)) return PNG_DEC(BAD_HANDLE);
    if (!p || p->format>1) return PNG_DEC(BAD_PARAM);
    if (!p->png || !p->image) return PNG_DEC(BAD_ADDRESS);
    PngInfo info;
    int32_t r=png_header(p->png,p->png_size,&info);
    if (r) return r;
    const uint32_t pitch=p->pitch ? p->pitch : info.width*4;
    if ((uint64_t)info.width*info.height>MAX_PIXELS || pitch<(uint64_t)info.width*4 || (uint64_t)pitch*(info.height-1)+(uint64_t)info.width*4>p->image_size) return PNG_DEC(BAD_SIZE);
    int w,h,channels;
    unsigned char *rgba=stbi_load_from_memory(p->png,(int)p->png_size,&w,&h,&channels,4);
    if (!rgba) { fprintf(stderr,"Runtime: PNG not decoded (%s)\n",stbi_failure_reason()); return PNG_DEC(OVERFLOW_OR_DECODE); }
    /* Images without transparency get the alpha value the game asks for. */
    if (channels!=4 && channels!=2) for (size_t i=0;i<(size_t)w*(size_t)h;++i) rgba[i*4+3]=(unsigned char)p->alpha;
    put_rows(rgba,(uint32_t)w,(uint32_t)h,1,p->image,pitch,p->format==1);
    stbi_image_free(rgba);
    if (out) *out=info;
    return w>32767 || h>32767 ? 0 : (int32_t)((uint32_t)w<<16 | (uint32_t)h);
}

/* ---- PNG encoder ---- */
typedef struct { uint32_t size, attribute, max_width, max_filters; } PngEncCreate;
typedef struct {
    const unsigned char *image; unsigned char *png; uint32_t image_size, png_size, width, height, pitch;
    uint16_t format, color_space, bit_depth, clut, filter, level;
} PngEncode;
typedef struct { uint32_t size, height; } EncodeResult;
typedef struct { unsigned char *out; size_t size, used; } Sink;
static void sink_write(void *context, void *data, int size) {
    Sink *s=context;
    if (s->used+(size_t)size<=s->size) memcpy(s->out+s->used,data,(size_t)size);
    s->used+=(size_t)size;
}
/* Tightly packed copy with `channels` bytes per pixel, red first. */
static unsigned char *pack(const unsigned char *image, uint32_t width, uint32_t height, uint32_t pitch, int bgr, int channels) {
    unsigned char *packed=malloc((size_t)width*height*(size_t)channels), *d=packed;
    if (!packed) return NULL;
    for (uint32_t y=0;y<height;++y) {
        const unsigned char *s=image+(size_t)y*pitch;
        for (uint32_t x=0;x<width;++x,s+=4,d+=channels) {
            d[0]=s[bgr ? 2 : 0]; d[1]=s[1]; d[2]=s[bgr ? 0 : 2];
            if (channels==4) d[3]=s[3];
        }
    }
    return packed;
}
static ABI int32_t png_enc_memory(const PngEncCreate *p) {
    if (!p) return PNG_ENC(BAD_ADDRESS);
    if (p->attribute) return PNG_ENC(BAD_PARAM);
    return p->max_width-1>1000000 ? PNG_ENC(BAD_SIZE) : WORK_SIZE;
}
static ABI int32_t png_enc_create(const PngEncCreate *p, void *memory, uint32_t size, void **handle) {
    int32_t need=png_enc_memory(p);
    if (need<0) return need;
    if (!memory || !handle) return PNG_ENC(BAD_ADDRESS);
    if (size<(uint32_t)need) return PNG_ENC(BAD_SIZE);
    *handle=codec_new(KIND_PNG_ENC,memory,p->max_width); return 0;
}
static ABI int32_t png_enc_delete(void *handle) { Codec *c=codec_of(KIND_PNG_ENC,handle); if (!c) return PNG_ENC(BAD_HANDLE); c->self=NULL; return 0; }
static ABI int32_t png_enc_encode(void *handle, const PngEncode *p, EncodeResult *out) {
    if (!codec_of(KIND_PNG_ENC,handle)) return PNG_ENC(BAD_HANDLE);
    if (!p || p->format>1 || (p->color_space!=3 && p->color_space!=19) || p->bit_depth!=8) return PNG_ENC(BAD_PARAM);
    if (!p->image || !p->png) return PNG_ENC(BAD_ADDRESS);
    const uint32_t pitch=p->pitch ? p->pitch : p->width*4;
    if (!p->width || !p->height || (uint64_t)p->width*p->height>MAX_PIXELS || pitch<(uint64_t)p->width*4 ||
        (uint64_t)pitch*(p->height-1)+(uint64_t)p->width*4>p->image_size) return PNG_ENC(BAD_SIZE);
    const int channels=p->color_space==19 ? 4 : 3;
    unsigned char *packed=pack(p->image,p->width,p->height,pitch,p->format==1,channels);
    Sink sink={p->png,p->png_size,0};
    const int ok=packed && stbi_write_png_to_func(sink_write,&sink,(int)p->width,(int)p->height,channels,packed,(int)p->width*channels);
    free(packed);
    if (!ok) return PNG_ENC(0x20);
    if (sink.used>sink.size) return PNG_ENC(ENC_OVERFLOW);
    if (out) { out->size=(uint32_t)sink.used; out->height=p->height; }
    return (int32_t)sink.used;
}

/* ---- JPEG decoder ---- */
typedef struct { uint32_t size, mode, max_width; } JpgCreate;
typedef struct { const unsigned char *jpeg; uint32_t size; uint16_t mode, ratio; } JpgParse;
typedef struct {
    uint32_t width, height; uint16_t color_space, components; uint8_t id[4], sampling[4];
    uint32_t mode, needed_mode, out_width, out_height;
} JpgInfo;
_Static_assert(sizeof(JpgInfo)==0x24,"JPEG image information layout");
typedef struct {
    const unsigned char *jpeg; unsigned char *image; void *coefficients; uint32_t jpeg_size, image_size, coefficients_size;
    uint16_t mode, ratio, format, alpha; uint32_t pitch;
} JpgDecode;
_Static_assert(sizeof(JpgDecode)==0x30,"JPEG decode parameter layout");
static int32_t jpg_header(const unsigned char *p, uint32_t size, uint32_t mode, uint32_t ratio, JpgInfo *info) {
    if (size<4 || p[0]!=0xff || p[1]!=0xd8) return JPG_DEC(BAD_DATA);
    memset(info,0,sizeof(*info));
    for (uint64_t at=2;at+4<size;) {
        if (p[at]!=0xff) { ++at; continue; }
        const unsigned marker=p[at+1];
        if (marker==0xff) { ++at; continue; }
        if (marker==0xd9 || marker==0xda) break;
        const uint32_t length=(uint32_t)p[at+2]<<8 | p[at+3];
        if (marker>=0xc0 && marker<=0xc2 && at+10<=size) {
            info->height=(uint32_t)p[at+5]<<8 | p[at+6]; info->width=(uint32_t)p[at+7]<<8 | p[at+8];
            info->components=p[at+9];
            for (uint64_t c=0;c<info->components && c<4 && at+12+c*3<size;++c) { info->id[c]=p[at+10+c*3]; info->sampling[c]=p[at+11+c*3]; }
            break;
        }
        at+=2+(uint64_t)length;
    }
    if (!info->width || !info->height) return JPG_DEC(OVERFLOW_OR_DECODE);
    info->color_space=info->components==1 ? 2 : info->components==3 ? 1 : 0;
    info->mode=mode; info->needed_mode=info->components==1 || info->sampling[0]!=0x11 ? 1 : 2;
    info->out_width=(info->width+ratio-1)/ratio; info->out_height=(info->height+ratio-1)/ratio;
    return 0;
}
static int bad_ratio(uint32_t r) { return r!=1 && r!=2 && r!=4 && r!=8; }
static ABI int32_t jpg_dec_memory(const JpgCreate *p) {
    if (!p) return JPG_DEC(BAD_ADDRESS);
    if (p->size!=sizeof(*p)) return JPG_DEC(BAD_SIZE);
    if (p->mode<1 || p->mode>2 || !p->max_width || p->max_width>0xffff) return JPG_DEC(BAD_PARAM);
    return WORK_SIZE;
}
static ABI int32_t jpg_dec_create(const JpgCreate *p, void *memory, uint32_t size, void **handle) {
    int32_t need=jpg_dec_memory(p);
    if (need<0) return need;
    if (!memory || !handle) return JPG_DEC(BAD_ADDRESS);
    if (size<(uint32_t)need) return JPG_DEC(BAD_SIZE);
    *handle=codec_new(KIND_JPG_DEC,memory,p->max_width); return 0;
}
static ABI int32_t jpg_dec_delete(void *handle) { Codec *c=codec_of(KIND_JPG_DEC,handle); if (!c) return JPG_DEC(BAD_HANDLE); c->self=NULL; return 0; }
static ABI int32_t jpg_dec_header(const JpgParse *p, JpgInfo *info) {
    if (!p || !p->jpeg || !info) return JPG_DEC(BAD_ADDRESS);
    if (!p->size) return JPG_DEC(BAD_SIZE);
    if (p->mode>1 || bad_ratio(p->ratio)) return JPG_DEC(BAD_PARAM);
    return jpg_header(p->jpeg,p->size,p->mode,p->ratio,info);
}
static ABI int32_t jpg_dec_decode(void *handle, const JpgDecode *p, JpgInfo *out) {
    if (!codec_of(KIND_JPG_DEC,handle)) return JPG_DEC(BAD_HANDLE);
    if (!p || !p->jpeg || !p->image) return JPG_DEC(BAD_ADDRESS);
    if (!p->jpeg_size || !p->image_size) return JPG_DEC(BAD_SIZE);
    if (p->mode>1 || bad_ratio(p->ratio) || p->alpha>255 || (p->format>1 && p->format!=10 && p->format!=11)) return JPG_DEC(BAD_PARAM);
    JpgInfo info;
    int32_t r=jpg_header(p->jpeg,p->jpeg_size,p->mode,p->ratio,&info);
    if (r) return r;
    const uint32_t w=info.out_width, h=info.out_height, bytes=p->format==11 ? 1 : p->format==10 ? 2 : 4;
    const uint32_t row=(p->format==10 ? (w+1)&~1u : w)*bytes, pitch=p->pitch ? p->pitch : row;
    if ((uint64_t)info.width*info.height>MAX_PIXELS || pitch<row || (uint64_t)pitch*(h-1)+row>p->image_size) return JPG_DEC(BAD_SIZE);
    int full_w,full_h,channels;
    unsigned char *rgba=stbi_load_from_memory(p->jpeg,(int)p->jpeg_size,&full_w,&full_h,&channels,4);
    if (!rgba) { fprintf(stderr,"Runtime: JPEG not decoded (%s)\n",stbi_failure_reason()); return JPG_DEC(OVERFLOW_OR_DECODE); }
    for (uint32_t y=0;y<h;++y) {
        const unsigned char *line=rgba+(size_t)y*p->ratio*(size_t)full_w*4;
        unsigned char *d=p->image+(size_t)y*pitch;
        for (uint32_t x=0;x<w;++x) {
            const unsigned char *s=line+(size_t)x*p->ratio*4;
            const int luma=(s[0]*77+s[1]*150+s[2]*29)>>8;
            if (p->format==11) d[x]=(unsigned char)luma;
            else if (p->format==10) { /* Y U Y V: the pair shares the colour of its first pixel */
                d[x*2]=(unsigned char)luma;
                if (!(x&1)) {
                    d[x*2+1]=(unsigned char)(128+((s[2]-luma)*144>>8)); d[x*2+3]=(unsigned char)(128+((s[0]-luma)*182>>8));
                    d[x*2+2]=(unsigned char)luma;
                }
            } else {
                const int bgr=p->format==1;
                d[x*4]=s[bgr ? 2 : 0]; d[x*4+1]=s[1]; d[x*4+2]=s[bgr ? 0 : 2]; d[x*4+3]=(unsigned char)(p->alpha ? p->alpha : 255);
            }
        }
    }
    stbi_image_free(rgba);
    if (out) *out=info;
    return (int32_t)(w<<16 | (h & 0xffff));
}

/* ---- JPEG encoder ---- */
typedef struct { uint32_t size, attribute; } JpgEncCreate;
typedef struct {
    const unsigned char *image; unsigned char *jpeg; uint32_t image_size, jpeg_size, width, height, pitch;
    uint16_t format, mode, color_space; uint8_t sampling, compression; int32_t restart;
} JpgEncode;
_Static_assert(sizeof(JpgEncode)==0x30,"JPEG encode parameter layout");
static ABI int32_t jpg_enc_memory(const JpgEncCreate *p) {
    if (!p) return JPG_ENC(BAD_ADDRESS);
    if (p->size!=sizeof(*p)) return JPG_ENC(BAD_SIZE);
    return p->attribute ? JPG_ENC(BAD_PARAM) : WORK_SIZE;
}
static ABI int32_t jpg_enc_create(const JpgEncCreate *p, void *memory, uint32_t size, void **handle) {
    int32_t need=jpg_enc_memory(p);
    if (need<0) return need;
    if (!memory || !handle) return JPG_ENC(BAD_ADDRESS);
    if (size<(uint32_t)need) return JPG_ENC(BAD_SIZE);
    *handle=codec_new(KIND_JPG_ENC,memory,0); return 0;
}
static ABI int32_t jpg_enc_delete(void *handle) { Codec *c=codec_of(KIND_JPG_ENC,handle); if (!c) return JPG_ENC(BAD_HANDLE); c->self=NULL; return 0; }
static ABI int32_t jpg_enc_encode(void *handle, const JpgEncode *p, EncodeResult *out) {
    if (!codec_of(KIND_JPG_ENC,handle)) return JPG_ENC(BAD_HANDLE);
    if (!p || !p->image || !p->jpeg) return JPG_ENC(BAD_ADDRESS);
    if (!p->image_size || !p->jpeg_size) return JPG_ENC(BAD_SIZE);
    const uint32_t bytes=p->format==11 ? 1 : p->format==10 ? 2 : 4;
    if ((p->format>1 && p->format!=10 && p->format!=11) || !p->width || !p->height || p->width>0xffff || p->height>0xffff ||
        (uint64_t)p->width*p->height>MAX_PIXELS || p->pitch<(uint64_t)p->width*bytes || (uint64_t)p->pitch*p->height>p->image_size) return JPG_ENC(BAD_PARAM);
    const int channels=p->format>1 ? 1 : 3;
    unsigned char *packed;
    if (p->format<=1) packed=pack(p->image,p->width,p->height,p->pitch,p->format==1,3);
    else { /* Y8, and the luma of Y8U8Y8V8 */
        packed=malloc((size_t)p->width*p->height);
        for (uint32_t y=0;packed && y<p->height;++y) for (uint32_t x=0;x<p->width;++x) packed[(size_t)y*p->width+x]=p->image[(size_t)y*p->pitch+(size_t)x*bytes];
    }
    int quality=100-p->compression;
    if (quality<30) quality=30;
    Sink sink={p->jpeg,p->jpeg_size,0};
    const int ok=packed && stbi_write_jpg_to_func(sink_write,&sink,(int)p->width,(int)p->height,channels,packed,quality);
    free(packed);
    if (!ok) return JPG_ENC(0x20);
    if (sink.used>sink.size) return JPG_ENC(ENC_OVERFLOW);
    if (out) { out->size=(uint32_t)sink.used; out->height=p->height; }
    return 0;
}

static const RuntimeExport exports[]={
    {"scePngDecQueryMemorySize",png_dec_memory}, {"scePngDecCreate",png_dec_create}, {"scePngDecDelete",png_dec_delete},
    {"scePngDecParseHeader",png_dec_header}, {"scePngDecDecode",png_dec_decode},
    {"scePngEncQueryMemorySize",png_enc_memory}, {"scePngEncCreate",png_enc_create}, {"scePngEncDelete",png_enc_delete},
    {"scePngEncEncode",png_enc_encode},
    {"sceJpegDecQueryMemorySize",jpg_dec_memory}, {"sceJpegDecCreate",jpg_dec_create}, {"sceJpegDecDelete",jpg_dec_delete},
    {"sceJpegDecParseHeader",jpg_dec_header}, {"sceJpegDecDecode",jpg_dec_decode},
    {"sceJpegEncQueryMemorySize",jpg_enc_memory}, {"sceJpegEncCreate",jpg_enc_create}, {"sceJpegEncDelete",jpg_enc_delete},
    {"sceJpegEncEncode",jpg_enc_encode},
};
uintptr_t runtime_images_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
