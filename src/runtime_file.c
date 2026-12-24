/* Guest file system: PS4 mount points mapped onto host directories.
 *   /app0, /hostapp  -> game package root (read-only by convention)
 *   /temp0, /download0, /download1, /data, and mounts added by SaveData -> user directory
 * Guest descriptors are small integers in our own table; stdio 0-2 pass through.
 * Paths containing ".." components are rejected rather than normalized. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <sys/prctl.h>
#endif
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
/* 64-bit sizes and times; directories are never opened as CRT descriptors. */
typedef struct _stat64 HostStat;
#define host_stat(path,s) _stat64(path,s)
#define host_fstat(fd,s) _fstat64(fd,s)
#define host_lseek _lseeki64
#define O_DIRECTORY 0x40000000 /* gow3 marker, removed before _open */
#else
typedef struct stat HostStat;
#define host_stat(path,s) stat(path,s)
#define host_fstat(fd,s) fstat(fd,s)
#define host_lseek lseek
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define MAX_FILES 1024
#define MAX_MOUNTS 16

typedef struct { int64_t sec, nsec; } GuestTimespec;
typedef struct {
    uint32_t dev, ino;
    uint16_t mode, nlink;
    uint32_t uid, gid, rdev;
    GuestTimespec atime, mtime, ctime;
    int64_t size, blocks;
    uint32_t blksize, flags, gen;
    int32_t lspare;
    GuestTimespec birthtime;
} GuestStat;
_Static_assert(sizeof(GuestStat)==120,"FreeBSD stat layout");

typedef struct { char *names; size_t count, *offsets; unsigned char *types; } Listing;
typedef struct { int used, host; Listing *dir; size_t position; int archive_reads; char path[512]; } File;
typedef struct { char guest[64]; char host[512]; } Mount;
static File files[MAX_FILES];
static Mount mounts[MAX_MOUNTS];
static size_t mount_count, opens, reads, writes, missing;
static uint64_t bytes_read;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;

int runtime_file_mount(const char *guest,const char *host) {
    pthread_mutex_lock(&lock);
    for (size_t i=0;i<mount_count;++i) if (!strcmp(mounts[i].guest,guest)) {
        snprintf(mounts[i].host,sizeof(mounts[i].host),"%s",host);
        pthread_mutex_unlock(&lock); return 0;
    }
    if (mount_count==MAX_MOUNTS || strlen(guest)>=64 || strlen(host)>=512) { pthread_mutex_unlock(&lock); return -1; }
    snprintf(mounts[mount_count].guest,64,"%s",guest);
    snprintf(mounts[mount_count].host,512,"%s",host);
    ++mount_count;
    pthread_mutex_unlock(&lock);
    return 0;
}
void runtime_file_unmount(const char *guest) {
    pthread_mutex_lock(&lock);
    for (size_t i=0;i<mount_count;++i) if (!strcmp(mounts[i].guest,guest)) {
        mounts[i]=mounts[--mount_count]; break;
    }
    pthread_mutex_unlock(&lock);
}
static char user_root[512]="user";
const char *runtime_file_user_dir(void) { return user_root; }
#ifndef _WIN32
static void list_folder(const char *dir,const char *shown,int depth,unsigned *lines);
static void *check_archives(void *folder);
#endif
void runtime_file_configure(const char *app0,const char *user) {
    char path[600];
    snprintf(user_root,sizeof(user_root),"%s",user);
    runtime_file_mount("/app0",app0);
    runtime_file_mount("/hostapp",app0);
    const char *writable[]={"temp0","download0","download1","data"};
    mkdir(user,0755);
    for (int i=0;i<4;++i) {
        snprintf(path,sizeof(path),"%s/%s",user,writable[i]);
        mkdir(path,0755);
        char guest[32]; snprintf(guest,sizeof(guest),"/%s",writable[i]);
        runtime_file_mount(guest,path);
    }
#ifndef _WIN32
    if (app0) {
        unsigned lines=0; list_folder(app0,"",0,&lines);
        char *folder=strdup(app0); pthread_t thread;
        if (folder) { if (pthread_create(&thread,NULL,check_archives,folder)) free(folder); else pthread_detach(thread); }
    }
#endif
}
#ifndef _WIN32
/* Once per start: the names and sizes in the game folder (two levels), to learn how this game stores its data. */
static void list_folder(const char *dir,const char *shown,int depth,unsigned *lines) {
    DIR *d=opendir(dir); if (!d) return;
    unsigned files=0; uint64_t bytes=0;
    for (struct dirent *e; (e=readdir(d));) {
        if (e->d_name[0]=='.') continue;
        char path[1400], name[600]; struct stat s;
        if ((size_t)snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)>=sizeof(path) || stat(path,&s)) continue;
        snprintf(name,sizeof(name),"%s%s",shown,e->d_name);
        if (S_ISDIR(s.st_mode)) {
            if (depth<1 && strlen(name)<sizeof(name)-2) { strcat(name,"/"); list_folder(path,name,depth+1,lines); }
            else ++files;
            continue;
        }
        ++files; bytes+=(uint64_t)s.st_size;
        if ((*lines)++<120) printf("Game folder: %s %lld bytes\n",name,(long long)s.st_size);
    }
    closedir(d);
    printf("Game folder: %s holds %u entries, %llu MiB in files\n",*shown ? shown : "(top)",files,(unsigned long long)(bytes>>20));
}
/* Every byte value about equally often (chi-square near 255). */
static int is_noise(const unsigned char *b,int n) {
    unsigned counts[256]={0};
    for (int i=0;i<n;++i) ++counts[b[i]];
    const double expected=n/256.0; double chi=0;
    for (int i=0;i<256;++i) chi+=(counts[i]-expected)*(counts[i]-expected);
    return chi/expected<340;
}
static int all_zero(const unsigned char *b,ssize_t n) { for (ssize_t i=0;i<n;++i) if (b[i]) return 0; return 1; }
/* The big .cak archives of the WWE 2K games hold everything. A bad unpack leaves stretches of zeros (or a cut end)
 * in a file of the right name and size, and the game then skips the archive without a word. One small read per
 * 4 MiB finds that. Runs beside the game start. */
static void *check_archives(void *folder) {
    enum { SAMPLE=4096, EDGE=65536 };
    const int64_t step=4<<20;
    const int64_t wide_step=16<<20; /* noise test */
    unsigned char *block=malloc(EDGE);
    DIR *d=block ? opendir(folder) : NULL;
    for (struct dirent *e; d && (e=readdir(d));) {
        const char *dot=strrchr(e->d_name,'.');
        if (!dot || strcasecmp(dot,".cak")) continue;
        char path[1400]; struct stat s;
        if ((size_t)snprintf(path,sizeof(path),"%s/%s",(const char *)folder,e->d_name)>=sizeof(path)) continue;
        const int h=open(path,O_RDONLY|O_CLOEXEC);
        if (h<0 || fstat(h,&s)) { printf("Game check: %s cannot be opened (error %d)\n",e->d_name,errno); if (h>=0) close(h); continue; }
        const int64_t size=s.st_size;
        unsigned samples=0, empty=0, failed=0; int64_t first_empty=-1;
        for (int64_t at=0;at+SAMPLE<=size;at+=step) {
            const ssize_t n=pread(h,block,SAMPLE,at);
            ++samples;
            if (n!=SAMPLE) ++failed;
            else if (all_zero(block,n)) { ++empty; if (first_empty<0) first_empty=at; }
        }
        /* Noise (scrambled data) per 256 MiB: 0 none ... 9 nearly all, # all of it. Packed data is not quite noise. */
        char noise[160]; int shown=0; unsigned noisy=0, taken=0;
        for (int64_t at=0;at+EDGE<=size && shown<(int)sizeof(noise)-2;at+=wide_step) {
            if (pread(h,block,EDGE,at)==EDGE && is_noise(block,EDGE)) ++noisy;
            if (++taken==16 || at+wide_step+EDGE>size) { noise[shown++]=noisy==taken ? '#' : (char)('0'+noisy*10/taken); noisy=taken=0; }
        }
        noise[shown]=0;
        const int64_t edge=size<EDGE ? size : EDGE;
        char start[33]="";
        ssize_t n=pread(h,block,(size_t)edge,0);
        const int start_empty=n!=edge || all_zero(block,n);
        /* Every archive starts with this mark; the game takes no other. */
        const int marked=n>=4 && !memcmp(block,"FDIR",4);
        for (int i=0;i<16 && i<n;++i) snprintf(start+i*2,3,"%02x",block[i]);
        n=pread(h,block,(size_t)edge,size-edge);
        const int end_empty=n!=edge || all_zero(block,n);
        close(h);
        printf("Game check: %s %s, %lld bytes, %u of %u places empty, %u unreadable, first empty at %lld MiB, start %s, end %s, first bytes %s, noise %s\n",
            e->d_name,empty*20>=samples || failed || start_empty || end_empty ? "DAMAGED" : marked ? "ok" : "WRONG START (no FDIR mark)",(long long)size,empty,samples,failed,
            (long long)(first_empty<0 ? -1 : first_empty>>20),start_empty ? "EMPTY" : "ok",end_empty ? "EMPTY" : "ok",start,noise);
    }
    if (d) closedir(d);
    free(block); free(folder);
    fflush(stdout);
    return NULL;
}
#endif
static int is_archive(const char *path) { const size_t n=strlen(path); return n>4 && !strcasecmp(path+n-4,".cak"); }
/* The game opens an archive, reads its directory and closes it, then opens it a second time to use it. One that is
 * not opened again was refused, and everything in it is missing for the game. */
static void note_archive(const char *path) {
    static char last[128]; static unsigned times;
    static pthread_mutex_t archive_lock=PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&archive_lock);
    if (strcmp(last,path)) {
        if (times==1) printf("Game check: ARCHIVE REFUSED by the game: %s (opened once, not used)\n",last);
        snprintf(last,sizeof(last),"%s",path); times=0;
    }
    ++times;
    pthread_mutex_unlock(&archive_lock);
}
/* Resolve a guest path to a host path; returns 0 or a host errno. */
static int translate(const char *guest,char *out,size_t size) {
    if (!guest || !*guest) return ENOENT;
    char buffer[1024];
    if (guest[0]!='/') snprintf(buffer,sizeof(buffer),"/app0/%s",guest);
    else snprintf(buffer,sizeof(buffer),"%s",guest);
    for (const char *p=buffer;(p=strstr(p,".."));p+=2)
        if ((p==buffer || p[-1]=='/') && (p[2]==0 || p[2]=='/')) return EACCES;
    pthread_mutex_lock(&lock);
    size_t best=0; const Mount *m=NULL;
    for (size_t i=0;i<mount_count;++i) {
        size_t n=strlen(mounts[i].guest);
        if (!strncmp(buffer,mounts[i].guest,n) && (buffer[n]=='/' || !buffer[n]) && n>best) { best=n; m=&mounts[i]; }
    }
    int result=0;
    if (!m) result=ENOENT;
    else if ((size_t)snprintf(out,size,"%s%s",m->host,buffer+best)>=size) result=ENAMETOOLONG;
    pthread_mutex_unlock(&lock);
    if (result==ENOENT) fprintf(stderr,"Runtime: no mount for guest path %s\n",guest);
    return result;
}
static int host_flags(int flags) {
    int r;
    switch (flags&3) { case 0: r=O_RDONLY; break; case 1: r=O_WRONLY; break; default: r=O_RDWR; }
    if (flags&0x4) r|=O_NONBLOCK;
    if (flags&0x8) r|=O_APPEND;
    if (flags&0x80) r|=O_SYNC;
    if (flags&0x200) r|=O_CREAT;
    if (flags&0x400) r|=O_TRUNC;
    if (flags&0x800) r|=O_EXCL;
    if (flags&0x20000) r|=O_DIRECTORY;
#ifdef _WIN32
    r|=O_BINARY;
#endif
    return r|O_CLOEXEC;
}
static void free_listing(Listing *l) { if (l) { free(l->names); free(l->offsets); free(l->types); free(l); } }
static Listing *list_directory(const char *path) {
    DIR *d=opendir(path);
    if (!d) return NULL;
    Listing *l=calloc(1,sizeof(*l));
    size_t capacity=0,bytes=0,cap_names=0;
    struct dirent *e;
    while (l && (e=readdir(d))) {
        size_t n=strlen(e->d_name)+1;
        if (l->count==capacity) {
            capacity=capacity ? capacity*2 : 64;
            l->offsets=realloc(l->offsets,capacity*sizeof(size_t));
            l->types=realloc(l->types,capacity);
        }
        if (bytes+n>cap_names) { cap_names=(bytes+n)*2; l->names=realloc(l->names,cap_names); }
        if (!l->offsets || !l->types || !l->names) { fputs("Out of memory listing directory\n",stderr); exit(1); }
        memcpy(l->names+bytes,e->d_name,n);
        l->offsets[l->count]=bytes;
#ifdef _WIN32
        /* MinGW's dirent has no d_type. */
        char child[1100]; HostStat entry;
        snprintf(child,sizeof(child),"%s/%s",path,e->d_name);
        l->types[l->count]=host_stat(child,&entry) ? 0 : S_ISDIR(entry.st_mode) ? 4 : S_ISREG(entry.st_mode) ? 8 : 0;
#else
        unsigned char type=e->d_type;
        if (type==DT_LNK || type==DT_UNKNOWN) {
            struct stat entry;
            if (!fstatat(dirfd(d),e->d_name,&entry,0))
                type=S_ISDIR(entry.st_mode) ? DT_DIR : S_ISREG(entry.st_mode) ? DT_REG : type;
        }
        l->types[l->count]=type==DT_DIR ? 4 : type==DT_REG ? 8 : type==DT_LNK ? 10 : 0;
#endif
        ++l->count; bytes+=n;
    }
    closedir(d);
    return l;
}
static void convert_stat(const HostStat *s,GuestStat *g) {
    memset(g,0,sizeof(*g));
    g->dev=(uint32_t)s->st_dev; g->ino=(uint32_t)s->st_ino;
    g->nlink=(uint16_t)s->st_nlink;
    g->size=s->st_size;
#ifdef _WIN32
    /* FreeBSD mode bits: directories rwxr-xr-x, files rw-r--r--. */
    g->mode=(uint16_t)(S_ISDIR(s->st_mode) ? 0040755 : 0100644);
    g->blocks=(s->st_size+511)/512; g->blksize=4096;
    g->atime=(GuestTimespec){s->st_atime,0};
    g->mtime=(GuestTimespec){s->st_mtime,0};
    g->ctime=(GuestTimespec){s->st_ctime,0};
#else
    g->mode=(uint16_t)s->st_mode;
    g->blocks=s->st_blocks; g->blksize=(uint32_t)s->st_blksize;
    g->atime=(GuestTimespec){s->st_atim.tv_sec,s->st_atim.tv_nsec};
    g->mtime=(GuestTimespec){s->st_mtim.tv_sec,s->st_mtim.tv_nsec};
    g->ctime=(GuestTimespec){s->st_ctim.tv_sec,s->st_ctim.tv_nsec};
#endif
    g->birthtime=g->ctime;
}
static File *get(int fd) {
    if (fd<3 || fd>=MAX_FILES || !files[fd].used) return NULL;
    return &files[fd];
}
/* GOW3_AUDIO_TRACE=1: sound file opens and failed reads (missing game sounds). */
static int audio_trace(void) { static int v=-1; if (v<0) { const char *e=getenv("GOW3_AUDIO_TRACE"); v=e && e[0]=='1'; } return v; }
/* Game mounts (including linked mod overlays) are read-only. Saves use other mounts. */
static int game_path(const char *p) {
    if (!p || !*p) return 0;
    if (*p!='/') return 1;
    return (!strncmp(p,"/app0",5) && (!p[5] || p[5]=='/')) ||
           (!strncmp(p,"/hostapp",8) && (!p[8] || p[8]=='/'));
}
/* All operations return >=0 or -(host errno); wrappers adapt the convention. */
static int64_t do_open(const char *guest,int flags,int mode) {
    if (game_path(guest) && (flags & (3|0x8|0x200|0x400|0x800))) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
#ifdef _WIN32
    /* Windows cannot open a directory as a CRT descriptor: directories are listings only. */
    (void)mode;
    HostStat s;
    Listing *dir=NULL;
    int host=-1;
    if (!host_stat(path,&s) && S_ISDIR(s.st_mode)) {
        if (flags&3) return -EISDIR;
        if (!(dir=list_directory(path))) return -EACCES;
    } else if (flags&0x20000) {
        e=errno==ENOENT ? ENOENT : ENOTDIR;
        if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
        return -e;
    } else {
        host=open(path,host_flags(flags)&~O_DIRECTORY,_S_IREAD|_S_IWRITE);
        if (host<0) {
            e=errno;
            if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
            return -e;
        }
        if (host_fstat(host,&s)) memset(&s,0,sizeof(s));
    }
#else
    int host=open(path,host_flags(flags),mode ? mode : 0644);
    if (host<0) {
        e=errno;
        if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
        return -e;
    }
    struct stat s;
    Listing *dir=NULL;
    if (!fstat(host,&s) && S_ISDIR(s.st_mode)) dir=list_directory(path);
#endif
    pthread_mutex_lock(&lock);
    int fd=-1;
    for (int i=3;i<MAX_FILES;++i) if (!files[i].used) { fd=i; break; }
    if (fd<0) { pthread_mutex_unlock(&lock); if (host>=0) close(host); free_listing(dir); return -EMFILE; }
    files[fd]=(File){.used=1,.host=host,.dir=dir};
    snprintf(files[fd].path,sizeof(files[fd].path),"%s",guest);
    const size_t opened=++opens;
    pthread_mutex_unlock(&lock);
    if (is_archive(guest)) note_archive(guest);
    if (opened<=300) printf("Runtime: open(%s) -> fd %d, %lld bytes\n",guest,fd,(long long)s.st_size);
    if (audio_trace() && strstr(guest,"sound/")) printf("Audio trace: open(%s) -> fd %d, %lld bytes\n",guest,fd,(long long)s.st_size);
    const char *mod_trace=getenv("GOW3_MOD_TRACE"), *mod_root=getenv("GOW3_MODS_DIR");
    if (mod_trace && mod_trace[0]=='1' && mod_root) {
        char actual[PATH_MAX],root[PATH_MAX];
        static unsigned traced;
        if (realpath(path,actual) && realpath(mod_root,root)) {
            size_t n=strlen(root);
            if (!strncmp(actual,root,n) && (actual[n]=='/' || actual[n]=='\\') &&
                __atomic_fetch_add(&traced,1,__ATOMIC_RELAXED)<32)
                printf("Mods: open %s -> %s\n",guest,actual);
        }
    }
    return fd;
}
static int64_t do_close(int fd) {
    if (fd>=0 && fd<3) return 0;
    pthread_mutex_lock(&lock);
    File *f=get(fd);
    if (!f) { pthread_mutex_unlock(&lock); return -EBADF; }
    if (f->host>=0) close(f->host);
    free_listing(f->dir);
    *f=(File){0};
    pthread_mutex_unlock(&lock);
    return 0;
}
static int host_fd(int fd) {
    if (fd>=0 && fd<3) return fd;
    File *f=get(fd);
    return f ? f->host : -1;
}
#ifdef _WIN32
/* The CRT reads and writes at most INT_MAX bytes per call. */
static ssize_t host_read(int h,void *buffer,uint64_t size) { return read(h,buffer,(unsigned)(size>0x7ffff000 ? 0x7ffff000 : size)); }
static ssize_t host_write(int h,const void *buffer,uint64_t size) { return write(h,buffer,(unsigned)(size>0x7ffff000 ? 0x7ffff000 : size)); }
#else
#define host_read read
#define host_write write
#endif
/* Pages of the destination may be write-protected for GPU tracking: the kernel's copy then
 * fails with EFAULT instead of faulting to our handler. A user-mode write to each page first
 * goes through the handler, which unprotects it (and records the upcoming write). */
static void touch_for_write(void *buffer,uint64_t size) {
    if (!size) return;
    uintptr_t p=(uintptr_t)buffer & ~(uintptr_t)4095, end=(uintptr_t)buffer+size;
    for (; p<end; p+=4096) {
        volatile unsigned char *b=(volatile unsigned char *)(p<(uintptr_t)buffer ? (uintptr_t)buffer : p);
        *b=*b;
    }
}
/* The first reads of every opened archive: its header and directory, the part that decides whether the game takes it. */
static void trace_archive(int fd,uint64_t size,int64_t offset,int64_t n,const void *buffer) {
    enum { SHOWN=4 };
    if (fd<3 || fd>=MAX_FILES || files[fd].archive_reads>=SHOWN || !is_archive(files[fd].path)) return;
    ++files[fd].archive_reads;
    char hex[65]; hex[0]=0;
    for (int i=0;i<32 && i<n;++i) snprintf(hex+i*2,3,"%02x",((const unsigned char *)buffer)[i]);
    const char *name=strrchr(files[fd].path,'/');
    printf("Archive read: %s %llu @%lld -> %lld %s\n",name ? name+1 : files[fd].path,(unsigned long long)size,(long long)offset,(long long)n,hex);
}
/* Diagnostics (GOW3_TRACE_READS=count): who read which bytes, and what the first bytes of the data look like. */
static void trace_head(const char *kind,int fd,uint64_t size,int64_t offset,int64_t n,const void *buffer) {
    trace_archive(fd,size,offset,n,buffer);
    static int limit=-1;
    static int traced;
    if (limit<0) { const char *v=getenv("GOW3_TRACE_READS"); limit=v ? atoi(v) : 0; }
    if (traced>=limit || fd<0 || fd>=MAX_FILES) return;
    ++traced;
    char thread[32]="?"; 
#ifdef __ANDROID__
    prctl(PR_GET_NAME,(unsigned long)thread,0,0,0);
#endif
    char hex[100]; hex[0]=0;
    if (n>=48 && buffer) { const unsigned char *b=buffer; for (int i=0;i<48;++i) snprintf(hex+i*2,sizeof(hex)-i*2,"%02x",b[i]); }
    printf("Runtime: %s(%s, %llu @%lld) -> %lld [%s] head=%s\n",kind,files[fd].path,(unsigned long long)size,(long long)offset,(long long)n,thread,hex);
}
static int64_t do_read(int fd,void *buffer,uint64_t size) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    touch_for_write(buffer,size);
    ssize_t n=host_read(h,buffer,size);
    trace_head("read",fd,size,-1,n,buffer);
    if (n<0) { if (audio_trace()) printf("Audio trace: read(fd %d, %llu) failed, errno %d\n",fd,(unsigned long long)size,errno); return -errno; }
    __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_pread(int fd,void *buffer,uint64_t size,int64_t offset) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    touch_for_write(buffer,size);
    ssize_t n=pread(h,buffer,size,offset);
    trace_head("pread",fd,size,offset,n,buffer);
    if (n<0) { if (audio_trace()) printf("Audio trace: pread(fd %d, %llu @%lld) failed, errno %d\n",fd,(unsigned long long)size,(long long)offset,errno); return -errno; }
    __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_write(int fd,const void *buffer,uint64_t size) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    ssize_t n=host_write(h,buffer,size);
    if (n<0) return -errno;
    __atomic_add_fetch(&writes,1,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_pwrite(int fd,const void *buffer,uint64_t size,int64_t offset) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    ssize_t n=pwrite(h,buffer,size,offset);
    return n<0 ? -errno : n;
}
static int64_t do_lseek(int fd,int64_t offset,int whence) {
    File *f=get(fd);
    if (!f) return -EBADF;
    if (whence<0 || whence>2) return -EINVAL;
    if (f->dir) {
        /* Directory offsets are entry indices for getdirentries. */
        if (whence==0 && offset>=0) { f->position=(size_t)offset; return offset; }
        return -EINVAL;
    }
    int64_t r=host_lseek(f->host,offset,whence);
    return r<0 ? -errno : r;
}
static int64_t do_fstat(int fd,GuestStat *out) {
    int h=host_fd(fd);
    HostStat s;
#ifdef _WIN32
    if (h<0) { /* directory: a listing only, stat the path it was opened with */
        File *f=get(fd); char path[1024];
        if (!f || !f->dir) return -EBADF;
        if (!out) return -EFAULT;
        if (translate(f->path,path,sizeof(path)) || host_stat(path,&s)) return -EBADF;
        convert_stat(&s,out); return 0;
    }
#else
    if (h<0) return -EBADF;
#endif
    if (!out) return -EFAULT;
    if (host_fstat(h,&s)) return -errno;
    convert_stat(&s,out); return 0;
}
static int64_t do_stat(const char *guest,GuestStat *out) {
    char path[1024]; HostStat s;
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (!out) return -EFAULT;
    if (host_stat(path,&s)) return -errno;
    convert_stat(&s,out); return 0;
}
static int64_t do_getdents(int fd,char *buffer,uint64_t size,int64_t *basep) {
    pthread_mutex_lock(&lock);
    File *f=get(fd);
    int64_t result=0;
    if (!f) result=-EBADF;
    else if (!f->dir) result=-EINVAL;
    else if (!buffer) result=-EFAULT;
    else if (size<512) result=-EINVAL;
    else {
        if (basep) *basep=(int64_t)f->position;
        uint64_t written=0;
        while (f->position<f->dir->count) {
            const char *name=f->dir->names+f->dir->offsets[f->position];
            size_t n=strlen(name); if (n>255) n=255;
            uint16_t reclen=(uint16_t)((8+n+1+7)&~(size_t)7);
            if (written+reclen>size) break;
            char *p=buffer+written;
            memset(p,0,reclen);
            uint32_t ino=(uint32_t)f->position+1;
            memcpy(p,&ino,4); memcpy(p+4,&reclen,2);
            p[6]=(char)f->dir->types[f->position]; p[7]=(char)n;
            memcpy(p+8,name,n);
            written+=reclen; ++f->position;
        }
        result=(int64_t)written;
    }
    pthread_mutex_unlock(&lock);
    return result;
}
static int64_t path_op(const char *guest,int op,int mode) {
    if (game_path(guest)) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    int r= op==0 ? mkdir(path,mode ? mode : 0755) : op==1 ? rmdir(path) : unlink(path);
    return r ? -errno : 0;
}
static int64_t do_rename(const char *from,const char *to) {
    if (game_path(from) || game_path(to)) return -EROFS;
    char a[1024],b[1024];
    int e=translate(from,a,sizeof(a));
    if (!e) e=translate(to,b,sizeof(b));
    if (e) return -e;
#ifdef _WIN32
    /* POSIX rename replaces an existing target; the CRT's fails. */
    return MoveFileExA(a,b,MOVEFILE_REPLACE_EXISTING) ? 0 : -compat_errno_from_win32(GetLastError());
#else
    return rename(a,b) ? -errno : 0;
#endif
}
static int64_t do_ftruncate(int fd,int64_t length) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
#ifdef _WIN32
    return _chsize_s(h,length) ? -errno : 0;
#else
    return ftruncate(h,length) ? -errno : 0;
#endif
}
static int64_t do_truncate(const char *guest,int64_t length) {
    if (game_path(guest)) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
#ifdef _WIN32
    int h=open(path,O_RDWR|O_BINARY);
    if (h<0) return -errno;
    int r=_chsize_s(h,length) ? -errno : 0;
    close(h);
    return r;
#else
    return truncate(path,length) ? -errno : 0;
#endif
}
static int64_t do_fsync(int fd) { int h=host_fd(fd); if (h<0) return -EBADF; return fsync(h) ? -errno : 0; }
static int64_t do_access(const char *guest,int mode) {
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
#ifdef _WIN32
    return access(path,mode&6) ? -errno : 0; /* X_OK is invalid for the CRT */
#else
    return access(path,mode&7) ? -errno : 0;
#endif
}

/* Convention adapters: sceKernel* -> Orbis error codes, POSIX -> -1 + errno. */
static int64_t sce(int64_t r) { return r<0 ? ERR(runtime_guest_errno((int)-r)) : r; }
static int64_t posix(int64_t r) { if (r<0) { *runtime_errno()=runtime_guest_errno((int)-r); return -1; } return r; }
#define PAIR(name,params,args) \
    static ABI int64_t sce_##name params { return sce(do_##name args); } \
    static ABI int64_t posix_##name params { return posix(do_##name args); }
PAIR(open,(const char *p,int f,int m),(p,f,m))
PAIR(close,(int fd),(fd))
PAIR(read,(int fd,void *b,uint64_t n),(fd,b,n))
PAIR(pread,(int fd,void *b,uint64_t n,int64_t o),(fd,b,n,o))
PAIR(write,(int fd,const void *b,uint64_t n),(fd,b,n))
PAIR(pwrite,(int fd,const void *b,uint64_t n,int64_t o),(fd,b,n,o))
PAIR(lseek,(int fd,int64_t o,int w),(fd,o,w))
PAIR(fstat,(int fd,GuestStat *s),(fd,s))
PAIR(stat,(const char *p,GuestStat *s),(p,s))
PAIR(getdents,(int fd,char *b,uint64_t n,int64_t *base),(fd,b,n,base))
PAIR(rename,(const char *a,const char *b),(a,b))
PAIR(ftruncate,(int fd,int64_t l),(fd,l))
PAIR(truncate,(const char *p,int64_t l),(p,l))
PAIR(fsync,(int fd),(fd))
/* readv and friends: buffers in order, stopping at the first short transfer. offset -1: the file's own. */
typedef struct { void *base; uint64_t size; } GuestIovec;
static int64_t transfer(int fd,const GuestIovec *v,int count,int64_t offset,int write) {
    if (count<0 || count>1024 || (count && !v)) return -EINVAL;
    int64_t total=0;
    for (int i=0;i<count;++i) {
        if (!v[i].size) continue;
        const int64_t n=write ? (offset<0 ? do_write(fd,v[i].base,v[i].size) : do_pwrite(fd,v[i].base,v[i].size,offset+total))
                              : (offset<0 ? do_read(fd,v[i].base,v[i].size) : do_pread(fd,v[i].base,v[i].size,offset+total));
        if (n<0) return total ? total : n;
        total+=n;
        if ((uint64_t)n<v[i].size) break;
    }
    return total;
}
static int64_t do_readv(int fd,const GuestIovec *v,int n) { return transfer(fd,v,n,-1,0); }
static int64_t do_writev(int fd,const GuestIovec *v,int n) { return transfer(fd,v,n,-1,1); }
static int64_t do_preadv(int fd,const GuestIovec *v,int n,int64_t o) { return o<0 ? -EINVAL : transfer(fd,v,n,o,0); }
static int64_t do_pwritev(int fd,const GuestIovec *v,int n,int64_t o) { return o<0 ? -EINVAL : transfer(fd,v,n,o,1); }
PAIR(readv,(int fd,const GuestIovec *v,int n),(fd,v,n))
PAIR(writev,(int fd,const GuestIovec *v,int n),(fd,v,n))
PAIR(preadv,(int fd,const GuestIovec *v,int n,int64_t o),(fd,v,n,o))
PAIR(pwritev,(int fd,const GuestIovec *v,int n,int64_t o),(fd,v,n,o))
static ABI int64_t sce_getdents_plain(int fd,char *b,uint64_t n) { return sce(do_getdents(fd,b,n,NULL)); }
static ABI int64_t posix_getdents_plain(int fd,char *b,uint64_t n) { return posix(do_getdents(fd,b,n,NULL)); }
static ABI int64_t posix_access(const char *p,int m) { return posix(do_access(p,m)); }
static ABI int64_t sce_mkdir(const char *p,int m) { return sce(path_op(p,0,m)); }
static ABI int64_t posix_mkdir(const char *p,int m) { return posix(path_op(p,0,m)); }
static ABI int64_t sce_rmdir(const char *p) { return sce(path_op(p,1,0)); }
static ABI int64_t posix_rmdir(const char *p) { return posix(path_op(p,1,0)); }
static ABI int64_t sce_unlink(const char *p) { return sce(path_op(p,2,0)); }
static ABI int64_t posix_unlink(const char *p) { return posix(path_op(p,2,0)); }
static ABI int32_t sce_check_reachability(const char *p) {
    GuestStat s; return (int32_t)sce(do_stat(p,&s));
}

static const RuntimeExport exports[]={
    {"sceKernelOpen",sce_open}, {"open",posix_open}, {"_open",posix_open},
    {"sceKernelClose",sce_close}, {"close",posix_close}, {"_close",posix_close},
    {"sceKernelRead",sce_read}, {"read",posix_read}, {"_read",posix_read},
    {"sceKernelPread",sce_pread}, {"pread",posix_pread},
    {"sceKernelWrite",sce_write}, {"write",posix_write}, {"_write",posix_write},
    {"sceKernelPwrite",sce_pwrite}, {"pwrite",posix_pwrite},
    {"sceKernelLseek",sce_lseek}, {"lseek",posix_lseek},
    {"sceKernelFstat",sce_fstat}, {"fstat",posix_fstat},
    {"sceKernelStat",sce_stat}, {"stat",posix_stat},
    {"sceKernelGetdirentries",sce_getdents}, {"getdirentries",posix_getdents},
    {"sceKernelRename",sce_rename}, {"rename",posix_rename},
    {"sceKernelFtruncate",sce_ftruncate}, {"ftruncate",posix_ftruncate},
    {"sceKernelTruncate",sce_truncate}, {"truncate",posix_truncate},
    {"sceKernelFsync",sce_fsync}, {"fsync",posix_fsync},
    {"access",posix_access}, {"sceKernelCheckReachability",sce_check_reachability},
    {"sceKernelMkdir",sce_mkdir}, {"mkdir",posix_mkdir},
    {"sceKernelRmdir",sce_rmdir}, {"rmdir",posix_rmdir},
    {"sceKernelUnlink",sce_unlink}, {"unlink",posix_unlink},
    {"sceKernelReadv",sce_readv}, {"readv",posix_readv}, {"sceKernelWritev",sce_writev}, {"writev",posix_writev},
    {"_readv",posix_readv}, {"_writev",posix_writev}, {"_fstat",posix_fstat}, {"_getdirentries",posix_getdents},
    {"sceKernelPreadv",sce_preadv}, {"preadv",posix_preadv}, {"sceKernelPwritev",sce_pwritev}, {"pwritev",posix_pwritev},
    {"sceKernelGetdents",sce_getdents_plain}, {"getdents",posix_getdents_plain}, {"lstat",posix_stat},
    {"sceKernelFdatasync",sce_fsync}, {"fdatasync",posix_fsync},
};
uintptr_t runtime_file_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
/* Host-side helpers for other modules (e.g. SaveData, Fios). */
int64_t runtime_file_open(const char *p,int f,int m) { return do_open(p,f,m); }
int64_t runtime_file_close(int fd) { return do_close(fd); }
int64_t runtime_file_read(int fd,void *b,uint64_t n) { return do_read(fd,b,n); }
int64_t runtime_file_pread(int fd,void *b,uint64_t n,int64_t o) { return do_pread(fd,b,n,o); }
int64_t runtime_file_write(int fd,const void *b,uint64_t n) { return do_write(fd,b,n); }
int64_t runtime_file_pwrite(int fd,const void *b,uint64_t n,int64_t o) { return do_pwrite(fd,b,n,o); }
int64_t runtime_file_lseek(int fd,int64_t o,int w) { return do_lseek(fd,o,w); }
int64_t runtime_file_stat(const char *p,void *s) { return do_stat(p,s); }
int64_t runtime_file_fstat(int fd,void *s) { return do_fstat(fd,s); }
int64_t runtime_file_getdents(int fd,char *b,uint64_t n,int64_t *base) { return do_getdents(fd,b,n,base); }
int runtime_file_translate(const char *guest,char *out,size_t size) { return translate(guest,out,size); }
void runtime_file_totals(uint64_t *count,uint64_t *bytes) {
    *count=__atomic_load_n(&reads,__ATOMIC_RELAXED); *bytes=__atomic_load_n(&bytes_read,__ATOMIC_RELAXED);
}
void runtime_file_report(void) {
    printf("Runtime: files opened=%zu, reads=%zu (%llu bytes), writes=%zu, not found=%zu\n",
           opens,reads,(unsigned long long)bytes_read,writes,missing);
}

