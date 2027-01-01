#ifndef GOW3_RUNTIME_H
#define GOW3_RUNTIME_H
#ifdef __ANDROID__
#define GOW3_NO_SDL 1
#endif
#include <stdint.h>
#include <stddef.h>
#ifdef _WIN32
#include "compat_win.h"
/* No signals on Windows: the exception handler resumes the thread in gow3_longjmp
 * (gpu/shim/gow3_toggles.h uses the same buffer type). */
typedef gow3_jmp_buf sigjmp_buf;
#define sigsetjmp(buffer, save) gow3_setjmp(buffer)
#else
#include <setjmp.h>
#endif
/* Recovery point for speculative guest memory reads on this thread (probe.c fault handler). */
extern __thread sigjmp_buf *runtime_fault_recover;
/* Restarts the game (in-game settings menu, render resolution change). */
void runtime_restart(void);
/* The guest's calling convention for host functions it calls. Elsewhere than x86-64 the guest CPU
 * (guest_cpu.h) converts guest calls to the host's convention. */
#if defined(__x86_64__)
#define ABI __attribute__((sysv_abi))
#else
#define ABI
#endif
typedef void (ABI *GuestCallback)(void);
void runtime_start(uint64_t capabilities);
uintptr_t runtime_resolve(const char *name, int is_data);
void runtime_report(void);
/* A request the runtime does not know. Prints it and ends the game ("STOP: ..."), unless
 * GOW3_MISSING_IMPORTS=continue: then it returns and the caller answers with an error. */
void runtime_unsupported(const char *format, ...) __attribute__((format(printf,1,2)));
void runtime_finalize(void *dso);
uintptr_t runtime_mutex_resolve(const char *name);
void runtime_mutex_report(void);
uintptr_t runtime_memory_resolve(const char *name);
void runtime_memory_report(void);
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
const char *runtime_import_name(const char *name);
uintptr_t runtime_rwlock_resolve(const char *name);
void runtime_rwlock_report(void);
void runtime_set_libc_tls(const void *data, uint64_t filesz, uint64_t memsz);
/* Module IDs with dynamic TLS: 2 to RUNTIME_TLS_MODULES-1. */
#define RUNTIME_TLS_MODULES 64
void runtime_set_module_tls(uint64_t module, const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_procparam(void *param);
void *runtime_procparam(void);
void **runtime_application_heap_api(void);
uintptr_t runtime_thread_resolve(const char *name);
void runtime_thread_report(void);
void runtime_set_main_tls(const void *data, uint64_t filesz, uint64_t memsz, uint64_t align);
void runtime_thread_attach_main(void);
void *runtime_thread_static_tls(uint64_t offset);
int32_t *runtime_errno(void);
uintptr_t runtime_sema_resolve(const char *name);
void runtime_sema_report(void);
unsigned runtime_sema_waiters(uint32_t id);
uintptr_t runtime_time_resolve(const char *name);
void runtime_content_configure(const uint32_t values[5]);
uintptr_t runtime_content_resolve(const char *name);
void runtime_content_report(void);
typedef struct { const char *name; void *function; } RuntimeExport;
#define RUNTIME_LOOKUP(table, nid) runtime_lookup(table, sizeof(table)/sizeof(*(table)), nid)
const char *runtime_symbol(const char *nid);
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid);
uintptr_t runtime_kernel_resolve(const char *name);
uintptr_t runtime_file_resolve(const char *name);
uintptr_t runtime_services_resolve(const char *name);
/* runtime_common.c; attributes: ATTRIBUTE of the title's param.sfo. */
uintptr_t runtime_common_resolve(const char *name);
void runtime_common_configure(uint32_t attributes);
void runtime_file_report(void);
/* Reads by the game so far. */
void runtime_file_totals(uint64_t *count, uint64_t *bytes);
void runtime_idle_yield(void); /* sched_yield, or a short sleep for a thread that keeps yielding (heat) */
unsigned long long runtime_idle_rests(void);
void runtime_file_configure(const char *app0, const char *user);
int runtime_file_mount(const char *guest, const char *host);
void runtime_file_unmount(const char *guest);
int runtime_file_translate(const char *guest, char *out, size_t size);
int64_t runtime_file_open(const char *path, int flags, int mode);
int64_t runtime_file_close(int fd);
int64_t runtime_file_read(int fd, void *buffer, uint64_t size);
int64_t runtime_file_pread(int fd, void *buffer, uint64_t size, int64_t offset);
int64_t runtime_file_write(int fd, const void *buffer, uint64_t size);
int64_t runtime_file_pwrite(int fd, const void *buffer, uint64_t size, int64_t offset);
int64_t runtime_file_lseek(int fd, int64_t offset, int whence);
int64_t runtime_file_stat(const char *path, void *guest_stat);
int64_t runtime_file_fstat(int fd, void *guest_stat);
int64_t runtime_file_getdents(int fd, char *buffer, uint64_t size, int64_t *base);
void runtime_thread_keys_cleanup(void);
/* Guest-visible errno values are FreeBSD's. */
int32_t runtime_guest_errno(int host_errno);
void *runtime_low_map(size_t size, int prot);
/* Windows: reserves the PS4 user address range as a placeholder (no-op elsewhere). */
void runtime_memory_reserve(void);
/* Memory split of this game, before its first allocation: flexible bytes of the total. */
void runtime_memory_configure(uint64_t flexible, uint64_t total);
uintptr_t runtime_ajm_resolve(const char *name);
void runtime_ajm_report(void);
/* AjmDecMp3ParseFrame (guest layout). */
typedef struct {
    uint64_t frame_size;
    uint32_t num_channels, samples_per_channel, bitrate, sample_rate, encoder_delay, num_frames, total_samples, ofl_type;
} Mp3Frame;
typedef struct Mp3Decoder Mp3Decoder;
int runtime_mp3_parse(const unsigned char *data, uint32_t size, int parse_ofl, int layer3_only, Mp3Frame *frame);
Mp3Decoder *runtime_mp3_open(void);
void runtime_mp3_close(Mp3Decoder *decoder);
void runtime_mp3_reset(Mp3Decoder *decoder);
int runtime_mp3_decode(Mp3Decoder *decoder, const unsigned char *data, int size, float *pcm, int max_samples, int *channels);
uintptr_t runtime_videodec_resolve(const char *name);
uintptr_t runtime_audio_resolve(const char *name);
uintptr_t runtime_audio3d_resolve(const char *name);
uintptr_t runtime_images_resolve(const char *name);
/* Fixes for WWE 2K23 in its loaded image (code: the executable part), before the game starts. */
void runtime_wwe2k23_install(unsigned char *image, uint64_t code_size);
unsigned runtime_wwe2k23_find(const unsigned char *code, uint64_t size, const char *pattern, uint64_t *hits, unsigned most);
int runtime_wwe2k23_stuck(uint64_t place, uint64_t caller, uint64_t cond, uint64_t event); /* once a second while a match shows no picture: where its main thread waits; 1 when it was let go */
int runtime_wwe2k23_in_match(void);
int runtime_wwe2k23_status(void); /* a line for the log, when this is the game: 1 all goes on, 2 a loading stands still; else 0 */
void runtime_rwlock_waiting(void); /* who has and who wants the read/write locks somebody waits for */
unsigned runtime_cond_wake_all(void); /* wakes every thread that waits on a condition: they look again; how many */
void runtime_print_code(uint64_t from, uint64_t to); /* code of the game for the full log, by image offset */
/* From now on the game may use missing objects (null pointers): they read as zeros. For damaged game data. */
void runtime_allow_null(void);
void runtime_audio3d_report(void);
void runtime_audio_report(void);
uintptr_t runtime_pad_resolve(const char *name);
void runtime_pad_report(void);
void runtime_pad_presses(char *out, size_t size);
unsigned runtime_pad_press_count(void); /* buttons pressed so far */
uintptr_t runtime_rtc_resolve(const char *name);
const char *runtime_file_user_dir(void);
void runtime_savedata_configure(const char *title);
uintptr_t runtime_savedata_resolve(const char *name);
void runtime_savedata_report(void);
void runtime_remove_tree(const char *path);
/* OrbisSaveDataParam (1328 bytes) of a save directory of the current title. */
#define RUNTIME_SAVE_PARAM_SIZE 1328
int runtime_savedata_param(int32_t user, const char *dir, void *param);
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size);
void runtime_thread_attach_host(const char *name);
#endif
