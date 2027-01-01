/* Loader for the game's x86-64 image.
 *
 * The CPU side is architecture-independent: on x86-64 the guest code runs on the host CPU
 * (src/runtime_cpu.c), elsewhere it runs under FEXCore (cpu/, libgow3cpu.so). Everything that
 * crosses between host and guest goes through the boundary in src/guest_cpu.h, so this file has
 * no x86-64 machine-code assumptions of its own. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdatomic.h>
#include "runtime.h"
#include "gpu/shim/gow3_chip_speed.h"
#include "guest_cpu.h"
#include "orb_hook.h"
#include "cheat_hook.h"
#include "actor_hook.h"
#include "damage_hook.h"
#include "gpu/gow3gpu.h"
#if !defined(__GNUC__)
#error This loader requires GCC or Clang.
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <malloc.h>
#include <unistd.h>
#include <signal.h>
#include <ucontext.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <sys/prctl.h>
#ifdef __ANDROID__
#include <unwind.h>
#else
#include <execinfo.h>
#endif
#include <sys/syscall.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <sys/uio.h>
#endif

#if defined(__ANDROID__) && !defined(_WIN32)
typedef struct { void **frames; int count, max; } UnwindState;
static _Unwind_Reason_Code unwind_step(struct _Unwind_Context *context, void *argument) {
    UnwindState *state = argument;
    uintptr_t pc = _Unwind_GetIP(context);
    if (!pc) return _URC_END_OF_STACK;
    if (state->count >= state->max) return _URC_END_OF_STACK;
    state->frames[state->count++] = (void *)pc;
    return _URC_NO_REASON;
}
static int backtrace(void **frames, int max) {
    UnwindState state = {frames, 0, max};
    _Unwind_Backtrace(unwind_step, &state);
    return state.count;
}
#endif

typedef struct { uint64_t address, size, flags; } Segment;
typedef struct { uint64_t target, kind, value, addend; } Reloc;
static char (*names)[128];
static uint64_t import_count;
static unsigned char *image;
static size_t page_size;
typedef struct { uint64_t base, size, init, tls_address, tls_memsz, tls_filesz, tls_module; } LinkedModule;
static LinkedModule modules[64];
static uint64_t module_count;
static int entered_game;
/* GOW3_MISSING_IMPORTS=continue, for a game this runtime does not know yet: a PS4 function nobody
 * implements is reported and returns 0 instead of ending the game, so one run shows them all. */
static _Atomic unsigned *missing_calls; /* calls per import; NULL: the first one stops the game */
static _Atomic int64_t last_missing=-1;
static int gpu_enabled;
int vulkan_smoke(void);

static void fail(const char *message) { fprintf(stderr, "ERROR: %s\n", message); exit(1); }
static uint64_t read64(FILE *f) {
    unsigned char b[8];
    if (fread(b, 1, 8, f) != 8) fail("truncated boot file");
    uint64_t n = 0;
    for (int i = 7; i >= 0; --i) n = (n << 8) | b[i];
    return n;
}
static size_t round_page(size_t size) { return (size + page_size - 1) & ~(page_size - 1); }
static void *allocate(size_t size) {
    void *low=runtime_low_map(size,PROT_READ|PROT_WRITE);
    if (low) return low;
#ifdef _WIN32
    void *p = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) fail("VirtualAlloc failed");
#else
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) fail("mmap failed");
#endif
    return p;
}
static void protect(void *p, size_t size, unsigned flags) {
#ifdef _WIN32
    DWORD old, mode = PAGE_NOACCESS;
    if (flags & 1) mode = (flags & 2) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    else if (flags & 2) mode = PAGE_READWRITE;
    else if (flags & 4) mode = PAGE_READONLY;
    if (!VirtualProtect(p, size, mode, &old)) fail("VirtualProtect failed");
    FlushInstructionCache(GetCurrentProcess(), p, size);
#else
    int mode = ((flags & 4) ? PROT_READ : 0) | ((flags & 2) ? PROT_WRITE : 0) | ((flags & 1) ? PROT_EXEC : 0);
    if (mprotect(p, size, mode)) fail("mprotect failed");
#endif
}
static ABI uint64_t unresolved(uint32_t id, uintptr_t argument) {
    if (id >= import_count) fail("bad import trap index");
    if (missing_calls) {
        const uintptr_t from=guest_cpu_return_address((uintptr_t)__builtin_return_address(0))-(uintptr_t)image;
        const unsigned call=atomic_fetch_add_explicit(&missing_calls[id],1,memory_order_relaxed)+1;
        atomic_store_explicit(&last_missing,(int64_t)id,memory_order_relaxed);
        if (!(call&(call-1))) /* 1, 2, 4, 8...: one called every frame must not fill the log */
            printf("MISSING CALL: %s (%s), call %u from offset 0x%" PRIxPTR ", first argument 0x%" PRIxPTR ": returned 0\n",
                   names[id],runtime_import_name(names[id]),call,from,argument);
        return 0;
    }
    printf("STOP: first unsupported PS4 import: %s (index %u)\n", names[id], id);
    printf("API: %s\n", runtime_import_name(names[id]));
    printf("Caller return offset: 0x%" PRIxPTR "; first argument: 0x%" PRIxPTR "\n",
           guest_cpu_return_address((uintptr_t)__builtin_return_address(0)) - (uintptr_t)image, argument);
    uintptr_t caller=guest_cpu_return_address((uintptr_t)__builtin_return_address(0))-(uintptr_t)image;
    for (uint64_t m=0;m<module_count;++m)
        if (caller>=modules[m].base && caller-modules[m].base<modules[m].size)
            printf("Caller in linked module %" PRIu64 " (%s): +0x%" PRIxPTR "\n",m,m==0 ? "libc.prx" : "system module",caller-modules[m].base);
    runtime_report();
    puts(entered_game ? "Original guest entry instructions executed; game initialization is incomplete." :
                        "Native libc initialization is incomplete; game entry has not run.");
    fflush(NULL);
    _exit(20); /* no destructors: GPU, audio and guest threads are still running */
}
#if defined(GUEST_CPU_NATIVE) && !defined(_WIN32)
/* enter_on_stack(entry, arg0, arg1, stack_top): call entry(arg0,arg1) on a new stack.
 * x86-64 hosts only: elsewhere (libgow3cpu.so) guest calls go through guest_cpu_call, which
 * switches to the guest stack itself. */
void enter_on_stack(void *entry, void *arg0, void *arg1, void *top);
__asm__(".text\n.globl enter_on_stack\nenter_on_stack:\n"
        " push %rbp\n mov %rsp,%rbp\n and $-16,%rcx\n mov %rcx,%rsp\n"
        " mov %rdi,%rax\n mov %rsi,%rdi\n mov %rdx,%rsi\n call *%rax\n"
        " mov %rbp,%rsp\n pop %rbp\n ret\n");
#endif
static ABI void guest_exit(void) { puts("Runtime: process finalizer callback reached"); }
#ifdef _WIN32
static void describe_address(char *out, size_t size, uintptr_t address) {
    HMODULE module=NULL;
    char name[MAX_PATH]="?";
    if (image && address-(uintptr_t)image<0x20000000) { snprintf(out,size,"guest offset 0x%" PRIxPTR,address-(uintptr_t)image); return; }
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)address,&module) && module) {
        GetModuleFileNameA(module,name,sizeof(name));
        const char *base=strrchr(name,'\\');
        snprintf(out,size,"%s+0x%" PRIxPTR,base ? base+1 : name,address-(uintptr_t)module);
        return;
    }
    snprintf(out,size,"%p",(void *)address);
}
static int fatal_reported;
static LONG fatal_exception(EXCEPTION_POINTERS *info) {
    if (__atomic_exchange_n(&fatal_reported,1,__ATOMIC_ACQ_REL)) { Sleep(INFINITE); }
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    const CONTEXT *c=info->ContextRecord;
    char where[MAX_PATH+64];
    describe_address(where,sizeof(where),(uintptr_t)c->Rip);
    if (record->ExceptionCode==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2)
        fprintf(stderr,"Fault: %s access to %p at %s (thread %lu)\n",
                record->ExceptionInformation[0]==1 ? "write" : record->ExceptionInformation[0]==8 ? "execute" : "read",
                (void *)record->ExceptionInformation[1],where,GetCurrentThreadId());
    else
        fprintf(stderr,"Fault: exception 0x%08lx at %s (thread %lu)\n",record->ExceptionCode,where,GetCurrentThreadId());
    fprintf(stderr,"  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n",
            c->Rax,c->Rbx,c->Rcx,c->Rdx,c->Rsi,c->Rdi,c->Rbp,c->Rsp);
    if (gpu_enabled) gow3gpu_dump_guest_writes(info);
    /* rbp chain (guest and host code keep frame pointers). */
    uintptr_t rbp=(uintptr_t)c->Rbp;
    for (int depth=0; depth<24 && rbp; ++depth) {
        uintptr_t frame[2];
        SIZE_T got=0;
        if (!ReadProcessMemory(GetCurrentProcess(),(void *)rbp,frame,sizeof(frame),&got) || got!=sizeof(frame) || frame[0]<=rbp) break;
        describe_address(where,sizeof(where),frame[1]);
        fprintf(stderr,"  #%d %s\n",depth,where);
        rbp=frame[0];
    }
    fflush(NULL);
    TerminateProcess(GetCurrentProcess(),3);
    return EXCEPTION_CONTINUE_SEARCH;
}
static LONG CALLBACK vectored_fault(EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    DWORD code=record->ExceptionCode;
    if (code==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2) {
        /* GPU page tracking (write-protected guest pages) is resolved first. */
        if (gpu_enabled && gow3gpu_handle_fault(info,(void *)record->ExceptionInformation[1])) return EXCEPTION_CONTINUE_EXECUTION;
        if (runtime_fault_recover) {
            /* A speculative guest memory read (GPU draw preparation) faulted: the thread resumes
             * in gow3_longjmp, outside the exception dispatcher, back at its recovery point. */
            unsigned long long *buffer=*runtime_fault_recover;
            runtime_fault_recover=NULL;
            CONTEXT *c=info->ContextRecord;
            c->Rsp=((c->Rsp-128)&~(DWORD64)15)-40;
            c->Rcx=(DWORD64)(uintptr_t)buffer;
            c->Rdx=1;
            c->Rip=(DWORD64)(uintptr_t)gow3_longjmp;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code==EXCEPTION_ACCESS_VIOLATION || code==EXCEPTION_ILLEGAL_INSTRUCTION || code==EXCEPTION_PRIV_INSTRUCTION ||
        code==EXCEPTION_STACK_OVERFLOW || code==EXCEPTION_INT_DIVIDE_BY_ZERO || code==EXCEPTION_DATATYPE_MISALIGNMENT) {
        /* Faults in guest code, the loader or the runtime end the process with a report; drivers
         * and system libraries may handle their own exceptions. */
        uintptr_t rip=(uintptr_t)info->ContextRecord->Rip;
        HMODULE self=GetModuleHandleA(NULL), module=NULL;
        int ours=(image && rip-(uintptr_t)image<0x20000000) ||
                 (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)rip,&module) && module==self) ||
                 !module;
        if (ours) return fatal_exception(info);
    }
    /* GOW3_STRICT_HANDLES=1: a closed or invalid handle used anywhere is reported (diagnostics). */
    if (code==0xC0000008 /* STATUS_INVALID_HANDLE */) return fatal_exception(info);
    return EXCEPTION_CONTINUE_SEARCH;
}
static LONG WINAPI unhandled_fault(EXCEPTION_POINTERS *info) { return fatal_exception(info); }
/* Guest code reads its TCB with `mov rax, gs:[0]` (link_*.py rewrote fs:[0]); on Windows
 * the displacement becomes the TEB TLS slot that holds the guest TCB (runtime_thread.c). */
uint32_t runtime_thread_tcb_offset(void);
static uint64_t patch_tcb_loads(const Segment *segments, uint64_t count) {
    static const unsigned char load[]={0x65,0x48,0x8b,0x04,0x25,0,0,0,0};
    uint32_t displacement=runtime_thread_tcb_offset();
    uint64_t patched=0;
    for (uint64_t s=0;s<count;++s) {
        if (!(segments[s].flags&1) || segments[s].size<sizeof(load)) continue;
        unsigned char *at=image+segments[s].address, *end=at+segments[s].size-sizeof(load);
        for (; at<=end; ++at)
            if (at[0]==0x65 && !memcmp(at,load,sizeof(load))) { memcpy(at+5,&displacement,4); ++patched; at+=sizeof(load)-1; }
    }
    return patched;
}
#endif
#ifndef _WIN32
/* Reads n bytes (n <= 4096) from an address that may be unmapped, without faulting: the kernel's pipe write
 * reports EFAULT instead. Used only on the crash path. */
static int crash_copy(void *dst, uint64_t src, size_t n) {
    int p[2];
    if (src < 0x10000 || src > 0x7fffffffffffull || pipe(p)) return -1;
    int ok = write(p[1], (const void *)(uintptr_t)src, n) == (ssize_t)n && read(p[0], dst, n) == (ssize_t)n;
    close(p[0]); close(p[1]);
    return ok ? 0 : -1;
}
/* "MEM <label> <address>:<hex>": 0x100 bytes from 0x20 below the address (struct fields on both sides). */
static void crash_dump(const char *label, uint64_t addr, uint64_t before, size_t bytes) {
    unsigned char buf[0x200];
    if (bytes > sizeof(buf)) bytes = sizeof(buf);
    uint64_t start = (addr - before) & ~UINT64_C(15);
    if (crash_copy(buf, start, bytes)) {
        /* The bytes below can belong to an unmapped page. */
        start = addr & ~UINT64_C(15);
        if (crash_copy(buf, start, bytes)) return;
    }
    char out[0x200 * 2 + 96];
    int n = snprintf(out, sizeof(out), "MEM %s %lx:", label, (unsigned long)start);
    for (size_t k = 0; k < bytes; ++k) n += snprintf(out + n, sizeof(out) - n, "%02x", buf[k]);
    out[n++] = '\n';
    ssize_t w_ = write(2, out, n); (void)w_;
}
/* "CODEW <offset>:<base64>": the crashed function and what follows it, to work out a fix. */
static void crash_code_rows(const char *label, uint64_t from, uint64_t to) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (uint64_t row=from;row<to;row+=192) {
        unsigned char code[192]; char line[300];
        if (crash_copy(code,(uint64_t)(uintptr_t)image+row,sizeof(code))) continue;
        int n=snprintf(line,sizeof(line),"%s %lx:",label,(unsigned long)row);
        for (int i=0;i<192;i+=3) {
            const unsigned v=(unsigned)code[i]<<16 | (unsigned)code[i+1]<<8 | code[i+2];
            for (int k=0;k<4;++k) line[n++]=digits[v>>(18-6*k) & 63];
        }
        line[n++]='\n';
        ssize_t w_=write(2,line,(size_t)n); (void)w_;
    }
}
void runtime_print_code(uint64_t from, uint64_t to) { fflush(stdout); crash_code_rows("CODE64",from,to); }
static void crash_code(uint64_t offset) {
    crash_code_rows("CODEW",offset>0x1000 ? (offset-0x1000) & ~UINT64_C(63) : 0,offset+0x2400);
}
#if defined(__aarch64__) && defined(__linux__)
/* Ordered loads and stores of our own code (LDAR, LDAPR, STLR) at an unaligned guest address: x86
 * code may put any object there. Done with plain accesses and barriers, then the thread goes on. */
static int unaligned_ordered_access(int sig, const siginfo_t *info, void *context) {
    if (sig != SIGBUS || info->si_code != BUS_ADRALN) return 0;
    mcontext_t *m = &((ucontext_t *)context)->uc_mcontext;
    uint32_t op;
    memcpy(&op, (const void *)(uintptr_t)m->pc, 4);
    const uint32_t size = op >> 30, form = op & 0x3ffffc00u;
    const unsigned rn = (op >> 5) & 31, rt = op & 31;
    if (size < 1) return 0;
    const int load = form == 0x08dffc00u || form == 0x38bfc000u, store = form == 0x089ffc00u;
    if (!load && !store) return 0;
    void *address = (void *)(uintptr_t)(rn == 31 ? m->sp : m->regs[rn]);
    uint64_t value = 0;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (load) { memcpy(&value, address, (size_t)1 << size); if (rt != 31) m->regs[rt] = value; }
    else { if (rt != 31) value = m->regs[rt]; memcpy(address, &value, (size_t)1 << size); }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    m->pc += 4;
    static atomic_int noted;
    if (!atomic_exchange(&noted, 1)) {
        static const char text[] = "Runtime: unaligned ordered access handled\n";
        ssize_t w_ = write(2, text, sizeof(text) - 1); (void)w_;
    }
    return 1;
}
#else
static int unaligned_ordered_access(int sig, const siginfo_t *info, void *context) { (void)sig; (void)info; (void)context; return 0; }
#endif
/* The game used an object that is missing (guest_cpu_allow_null). Guest code was interrupted, so no lock of the
 * port is held and snprintf is fine. Each place of the game's code is reported once, 200 at most. */
static void missing_object(const GuestRegs *regs, uintptr_t address, int call) {
    enum { PLACES=200 };
    static _Atomic uint64_t places[PLACES];
    const uint64_t place=regs->rip-(uint64_t)(uintptr_t)image;
    int number=0;
    for (;;++number) {
        uint64_t known=0;
        if (number==PLACES) return;
        if (atomic_compare_exchange_strong(&places[number],&known,place)) break;
        if (known==place) return;
    }
    uint64_t callers[4]={0}, frame=regs->gpr[GUEST_RBP];
    for (int i=0;i<4;++i) {
        uint64_t pair[2];
        if (frame<0x100000 || crash_copy(pair,frame,16)) break;
        callers[i]=pair[1]-(uint64_t)(uintptr_t)image;
        if (callers[i]>=0x10000000) callers[i]=0;
        if (pair[0]<=frame) break;
        frame=pair[0];
    }
    char line[256];
    const int n=snprintf(line,sizeof(line),"Missing object %d: %s 0x%lx at offset 0x%lx, called from %lx %lx %lx %lx\n",number+1,
                         call ? "call of" : "access to",(unsigned long)address,(unsigned long)place,(unsigned long)callers[0],
                         (unsigned long)callers[1],(unsigned long)callers[2],(unsigned long)callers[3]);
    ssize_t written_=write(2,line,(size_t)n); (void)written_;
    /* The code there, for the complete log. */
    if (place>=0x200 && place<0x10000000) crash_code_rows("CODE64",(place-0x140) & ~UINT64_C(63),place+0x100);
}
static void fault(int sig, siginfo_t *info, void *context) {
    /* Null pointers of a game with damaged data can come in great numbers: first, without the search for GPU pages. */
    if ((uintptr_t)info->si_addr<0x100000 && guest_cpu_handle_null(sig,info,context,missing_object)) return;
    /* GPU page tracking (write-protected guest pages) is resolved first. */
    if (gpu_enabled && sig == SIGSEGV && gow3gpu_handle_fault(context, info->si_addr)) return;
    /* Faults the guest CPU itself raises (JIT bookkeeping) are handled and resumed. */
    if (guest_cpu_handle_fault(sig, info, context)) return;
    if (unaligned_ordered_access(sig, info, context)) return;
    /* Objects that are missing because the game's data is damaged. */
    if (guest_cpu_handle_null(sig, info, context, missing_object)) return;
    /* A speculative guest memory read (runtime_memory.c) failed: resume its recovery point. */
    if ((sig == SIGSEGV || sig == SIGBUS) && runtime_fault_recover) {
        sigjmp_buf *recover = runtime_fault_recover;
        runtime_fault_recover = NULL;
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, sig);
        pthread_sigmask(SIG_UNBLOCK, &unblock, NULL);
        siglongjmp(*recover, 1);
    }
    /* The process is terminating: dladdr/snprintf are acceptable here. */
    static atomic_int reporting;
    if (atomic_exchange(&reporting,1)) {
        /* Another thread crashed as well (often for the same reason): let the first one finish its report. */
        static const char text[]="Another thread crashed at the same time\n";
        ssize_t w_=write(2,text,sizeof(text)-1); (void)w_;
        for (int i=0;i<50;++i) { struct timespec t={0,100000000}; nanosleep(&t,NULL); }
        _exit(128+sig);
    }
    GuestRegs regs;
    const int in_guest = guest_cpu_signal_regs(context, &regs);
    uintptr_t rip = in_guest == GUEST_CPU_IN_GUEST ? (uintptr_t)regs.rip : guest_cpu_host_pc(context);
    char line[512];
    Dl_info where;
    if (rip - (uintptr_t)image < 0x10000000)
        snprintf(line, sizeof(line), "Guest fault (signal %d) at guest offset 0x%lx, address %p\n",
                 sig, (unsigned long)(rip - (uintptr_t)image), info->si_addr);
    else if (dladdr((void *)rip, &where) && where.dli_fname)
        snprintf(line, sizeof(line), "Host fault (signal %d) in %s+0x%lx (%s), address %p\n", sig, where.dli_fname,
                 (unsigned long)(rip - (uintptr_t)where.dli_fbase), where.dli_sname ? where.dli_sname : "?", info->si_addr);
    else
        snprintf(line, sizeof(line), "Fault (signal %d) at RIP %p, address %p\n", sig, (void *)rip, info->si_addr);
    { ssize_t written_=write(2, line, strlen(line)); (void)written_; }
    /* Code that was translated ahead of time: which of its functions this was (cpu/aot). */
    if (guest_cpu_ahead()) {
        void (*aot_report)(const void *)=NULL;
        void *const found=dlsym(RTLD_DEFAULT,"bbaot_crash_report");
        memcpy(&aot_report,&found,sizeof(found));
        if (aot_report) aot_report(context);
    }
    const int64_t missing = atomic_load_explicit(&last_missing, memory_order_relaxed);
    if (missing >= 0) {
        snprintf(line, sizeof(line), "Last missing PS4 function called before this: %s (%s)\n",
                 names[missing], runtime_import_name(names[missing]));
        ssize_t written_=write(2, line, strlen(line)); (void)written_;
    }
    if (in_guest) {
        static const char *const rn[GUEST_GPRS]={"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
        for (int r=0;r<GUEST_GPRS;r+=4) {
            snprintf(line,sizeof(line),"  %s=%016lx %s=%016lx %s=%016lx %s=%016lx\n",rn[r],(unsigned long)regs.gpr[r],rn[r+1],
                     (unsigned long)regs.gpr[r+1],rn[r+2],(unsigned long)regs.gpr[r+2],rn[r+3],(unsigned long)regs.gpr[r+3]);
            ssize_t written_=write(2,line,strlen(line)); (void)written_;
        }
        if (rip-(uintptr_t)image<0x10000000) {
            int n=snprintf(line,sizeof(line),"  code at fault:");
            for (int k=-8;k<24;++k) n+=snprintf(line+n,sizeof(line)-n," %02x",((const unsigned char *)rip)[k]);
            line[n++]='\n';
            ssize_t written_=write(2,line,n); (void)written_;
            /* Return addresses on the guest stack (guest offsets) show who called whom. */
            n=snprintf(line,sizeof(line),"  stack (image offsets):");
            const uint64_t *sp=(const uint64_t *)(uintptr_t)regs.gpr[GUEST_RSP];
            for (int k=0;k<24;++k) { uint64_t v=sp[k]; if (v-(uint64_t)(uintptr_t)image<0x10000000) n+=snprintf(line+n,sizeof(line)-n," %d:%lx",k,(unsigned long)(v-(uintptr_t)image)); }
            line[n++]='\n';
            written_=write(2,line,n); (void)written_;
            /* Code windows for offline disassembly: around the fault, and around the caller
             * (the return address above the frame pointer) and its caller. */
            uint64_t targets[3]={rip,0,0};
            const uint64_t *fp=(const uint64_t *)(uintptr_t)regs.gpr[GUEST_RBP];
            if ((uintptr_t)fp>=0x800000000ull) { targets[1]=fp[1]; const uint64_t *fp2=(const uint64_t *)(uintptr_t)fp[0]; if ((uintptr_t)fp2>=0x800000000ull) targets[2]=fp2[1]; }
            crash_code(rip-(uintptr_t)image);
            for (int t=1;t<3;++t) {
                if (!targets[t] || targets[t]-(uint64_t)(uintptr_t)image>=0x10000000) continue;
                const uint64_t before=0x200, length=0x260;
                if (targets[t]-(uint64_t)(uintptr_t)image<before) continue;
                const unsigned char *base=(const unsigned char *)(uintptr_t)(targets[t]-before);
                const uint64_t off=(uint64_t)(base-(const unsigned char *)image);
                for (int row=0;row<(int)length;row+=32) {
                    n=snprintf(line,sizeof(line),"CODE %lx:",(unsigned long)(off+row));
                    for (int k=0;k<32;++k) n+=snprintf(line+n,sizeof(line)-n,"%02x",base[row+k]);
                    line[n++]='\n';
                    written_=write(2,line,n); (void)written_;
                }
            }
        }
    }
    if (in_guest) {
        /* Which thread crashed, and what its registers point at (structures, locals, the stack). */
        static const char *const rl[GUEST_GPRS]={"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
        char tname[32]="?";
#ifdef __ANDROID__
        prctl(PR_GET_NAME,(unsigned long)tname,0,0,0);
#endif
        snprintf(line,sizeof(line),"  crashed thread: %s\n",tname);
        ssize_t w_=write(2,line,strlen(line)); (void)w_;
        for (int r=0;r<GUEST_GPRS;++r) if (r!=4 && r!=5) crash_dump(rl[r],regs.gpr[r],0x20,0x100);
        crash_dump("stack",regs.gpr[GUEST_RSP],0,0x200);
        /* One level deeper: what the objects in the saved registers point at. */
        {
            static const int objects[5]={3,12,13,14,15};
            for (int o=0, dumped=0;o<5;++o) for (int k=0;k<24 && dumped<32;++k) {
                uint64_t w;
                if (crash_copy(&w,regs.gpr[objects[o]]+(uint64_t)k*8,8)) break;
                if (w<0x1000000000ull || w>=0x2000000000ull) continue;
                char lab[24]; snprintf(lab,sizeof(lab),"%s+%x",rl[objects[o]],k*8);
                crash_dump(lab,w,0,0x60); ++dumped;
            }
        }
        /* Heap and thread-stack pointers saved on the stack: the structures the crashed function was working on. */
        {
            const uint64_t *words=(const uint64_t *)(uintptr_t)regs.gpr[GUEST_RSP];
            uint64_t seen[96]; int dumped=0;
            for (int k=0;k<160 && dumped<60;++k) {
                uint64_t w; if (crash_copy(&w,regs.gpr[GUEST_RSP]+(uint64_t)k*8,8)) break;
                (void)words;
                if (!((w>=0x1000000000ull && w<0x2000000000ull) || (w>=0x800000000ull && w<0x900000000ull))) continue;
                int dup=0; for (int j=0;j<dumped;++j) if ((seen[j]>>6)==(w>>6)) dup=1;
                if (dup) continue;
                seen[dumped++]=w;
                char lab[24]; snprintf(lab,sizeof(lab),"sp%d",k);
                crash_dump(lab,w,0x20,0x100);
                /* The first word of an object is often its vtable: dump that too. */
                uint64_t vt;
                if (!crash_copy(&vt,w,8) && vt>=0x800000000ull && vt<0x80ffffffffull && dumped<60) {
                    int vdup=0; for (int j=0;j<dumped;++j) if (seen[j]==vt) vdup=1;
                    if (!vdup) { seen[dumped++]=vt; snprintf(lab,sizeof(lab),"vt%d",k); crash_dump(lab,vt,0,0x100); }
                }
            }
        }
        /* The frame-pointer chain: who called whom, up to 14 frames, with the code around the deeper call sites. */
        {
            uint64_t fp=regs.gpr[GUEST_RBP];
            char bt[512]; int n=snprintf(bt,sizeof(bt),"  backtrace (image offsets):");
            for (int depth=0;depth<14 && fp>=0x800000000ull;++depth) {
                uint64_t pair[2];
                if (crash_copy(pair,fp,16)) break;
                const uint64_t ret=pair[1];
                if (ret-(uint64_t)(uintptr_t)image<0x10000000) {
                    n+=snprintf(bt+n,sizeof(bt)-n," %d:%lx",depth,(unsigned long)(ret-(uintptr_t)image));
                    if (depth>=2 && depth<9) {
                        const uint64_t start=ret-0xe0;
                        for (uint64_t row=0;row<0x120;row+=32) {
                            unsigned char buf[32];
                            if (crash_copy(buf,start+row,32)) break;
                            char out[96]; int m=snprintf(out,sizeof(out),"CODE %lx:",(unsigned long)(start+row-(uintptr_t)image));
                            for (int k=0;k<32;++k) m+=snprintf(out+m,sizeof(out)-m,"%02x",buf[k]);
                            out[m++]='\n';
                            ssize_t w3_=write(2,out,m); (void)w3_;
                        }
                    }
                }
                if (pair[0]<=fp) break;
                fp=pair[0];
            }
            bt[n++]='\n';
            ssize_t w4_=write(2,bt,n); (void)w4_;
        }
        crash_dump("frame",regs.gpr[GUEST_RBP],0x80,0x100);
    }
    /* One detector for every unsupported PS4 function: all that the game called before this, with counts. */
    if (missing_calls) {
        int listed=0;
        for (uint32_t id=0; id<import_count; ++id) {
            const unsigned calls=atomic_load_explicit(&missing_calls[id],memory_order_relaxed);
            if (!calls) continue;
            if (!listed++) { static const char head[]="Missing PS4 functions the game called (all of them):\n"; ssize_t w_=write(2,head,sizeof(head)-1); (void)w_; }
            snprintf(line,sizeof(line),"  MISSING-USED %s (%s) x%u\n",names[id],runtime_import_name(names[id]),calls);
            ssize_t w_=write(2,line,strlen(line)); (void)w_;
        }
    }
    if (gpu_enabled) gow3gpu_dump_guest_writes(context);
    /* Host call chain (frames with unwind info; guest frames end it). */
    void *frames[32];
    int depth = backtrace(frames, 32);
    for (int i = 2; i < depth; ++i) {
        if (dladdr(frames[i], &where) && where.dli_fname)
            snprintf(line, sizeof(line), "  #%d %s+0x%lx (%s)\n", i, where.dli_fname,
                     (unsigned long)((uintptr_t)frames[i] - (uintptr_t)where.dli_fbase), where.dli_sname ? where.dli_sname : "?");
        else
            snprintf(line, sizeof(line), "  #%d %p\n", i, frames[i]);
        ssize_t written_=write(2, line, strlen(line)); (void)written_;
    }
    _exit(128 + sig);
}
#endif
#ifndef _WIN32
/* Watchdog: dump RIP and the rbp frame chain of every thread (guest offsets
 * when inside the image). Reads use process_vm_readv so bad frames cannot fault. */
static uintptr_t exe_base;
static void write_hex(char *out, uint64_t v) {
    const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) out[i] = digits[(v >> (60 - i * 4)) & 15];
}
static void dump_frames(ucontext_t *uc) {
    char line[] = "  tid=0000000000000000 rip=0000000000000000 image-relative=0000000000000000 host-relative=0000000000000000\n";
    /* Guest registers come from the boundary: on x86-64 hosts the signal interrupted guest code;
     * with the JIT the signal may be in host code between guest calls (guest_cpu_host_pc). */
    GuestRegs regs;
    const int in_guest = guest_cpu_signal_regs(uc, &regs);
    uintptr_t rip = in_guest ? (uintptr_t)regs.rip : guest_cpu_host_pc(uc);
    uintptr_t rbp = in_guest ? (uintptr_t)regs.gpr[GUEST_RBP] : 0;
    uint64_t tid=(uint64_t)gettid();
    /* First argument register: the lock address when a thread waits on a futex. */
    char arg[]="  tid=0000000000000000 rdi=0000000000000000\n";
    write_hex(arg+6,tid); write_hex(arg+27,(uint64_t)(in_guest ? regs.gpr[GUEST_RDI] : 0));
    { ssize_t written_=write(2,arg,sizeof(arg)-1); (void)written_; }
    for (int depth=0; depth<24; ++depth) {
        write_hex(line+6,tid); write_hex(line+27,rip); write_hex(line+59,rip-(uintptr_t)image); write_hex(line+90,rip-exe_base);
        { ssize_t written_=write(2,line,sizeof(line)-1); (void)written_; }
        uintptr_t frame[2];
        struct iovec local={frame,sizeof(frame)}, remote={(void *)rbp,sizeof(frame)};
        if (!rbp || process_vm_readv(getpid(),&local,1,&remote,1,0)!=(ssize_t)sizeof(frame)) break;
        if (frame[0]<=rbp) break;
        rbp=frame[0]; rip=frame[1];
    }
}
/* Where the threads of the game are, for the status lines (the game goes on). The signal handler of every thread
 * fills one record, the status thread prints them. */
enum { STACKS=256, STACK_FRAMES=20 };
typedef struct { atomic_int ready; char name[17]; void *function; uint64_t args[4]; int depth; uint64_t frames[STACK_FRAMES]; int tid; GuestRegs regs; } ThreadStack;
static ThreadStack thread_stacks[STACKS];
static atomic_uint thread_stack_count;
static atomic_int short_stacks;
static uintptr_t *resolved_functions; /* by import, for the names */
static void short_stack(ucontext_t *uc) {
    GuestRegs regs;
    if (!guest_cpu_signal_regs(uc,&regs)) return; /* a thread of the port itself */
    const unsigned index=atomic_fetch_add(&thread_stack_count,1);
    if (index>=STACKS) return;
    ThreadStack *s=&thread_stacks[index];
    prctl(PR_GET_NAME,(unsigned long)s->name,0,0,0);
    s->tid=(int)syscall(SYS_gettid); s->regs=regs;
    s->function=guest_cpu_current_host_function();
    s->args[0]=regs.gpr[GUEST_RDI]; s->args[1]=regs.gpr[GUEST_RSI]; s->args[2]=regs.gpr[GUEST_RDX]; s->args[3]=regs.gpr[GUEST_R10];
    uintptr_t rip=(uintptr_t)regs.rip, rbp=(uintptr_t)regs.gpr[GUEST_RBP];
    for (s->depth=0;s->depth<STACK_FRAMES;) {
        s->frames[s->depth++]=rip-(uintptr_t)image;
        uintptr_t frame[2];
        struct iovec local={frame,sizeof(frame)}, remote={(void *)rbp,sizeof(frame)};
        if (!rbp || process_vm_readv(getpid(),&local,1,&remote,1,0)!=(ssize_t)sizeof(frame) || frame[0]<=rbp) break;
        rbp=frame[0]; rip=frame[1];
    }
    atomic_store(&s->ready,1);
}
static const char *function_name(const void *function) {
    if (!function) return "game code";
    for (uint64_t i=0;resolved_functions && i<import_count;++i)
        if (resolved_functions[i]==(uintptr_t)function) return runtime_import_name(names[i]);
    return "?";
}
static int same_place(const ThreadStack *a, const ThreadStack *b) {
    return a->function==b->function && a->depth==b->depth && !memcmp(a->frames,b->frames,sizeof(a->frames[0])*(size_t)a->depth);
}
/* A thread that stays in the same function of the game without calling anything runs in circles. Asks it 12 more
 * times for the places it passes, then prints its registers, what they point at and the whole function. */
static void report_spinning(const ThreadStack *first) {
    enum { TIMES=12 };
    uint64_t places[TIMES+1]; int count=1;
    ThreadStack last=*first;
    places[0]=first->frames[0];
    for (int time=0;time<TIMES;++time) {
        memset(&thread_stacks[0],0,sizeof(thread_stacks[0]));
        atomic_store(&thread_stack_count,0);
        atomic_store(&short_stacks,1);
        syscall(SYS_tgkill,getpid(),first->tid,SIGUSR2);
        struct timespec pause={0,30000000}; nanosleep(&pause,NULL);
        atomic_store(&short_stacks,0);
        const ThreadStack *s=&thread_stacks[0];
        if (!atomic_load(&s->ready) || s->tid!=first->tid) continue;
        if (s->function || s->depth!=first->depth || memcmp(s->frames+1,first->frames+1,sizeof(s->frames[0])*(size_t)(s->depth-1))) return; /* it moves on */
        int k=0;
        while (k<count && places[k]!=s->frames[0]) ++k;
        if (k==count) places[count++]=s->frames[0];
        last=*s;
    }
    static const char *const names_of[GUEST_GPRS]={"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
    uint64_t low=places[0], high=places[0];
    printf("Status: %s runs in circles at",first->name);
    for (int k=0;k<count;++k) { printf(" %llx",(unsigned long long)places[k]); if (places[k]<low) low=places[k]; if (places[k]>high) high=places[k]; }
    printf(", called from");
    for (int d=1;d<first->depth && !(first->frames[d]>>32);++d) printf(" %llx",(unsigned long long)first->frames[d]);
    printf("\n ");
    for (int r=0;r<GUEST_GPRS;++r) printf(" %s=%llx",names_of[r],(unsigned long long)last.regs.gpr[r]);
    printf("\n");
    fflush(stdout);
    if (high>=0x5120000 || low<0x1000) return; /* not in the game itself */
    for (int r=0;r<GUEST_GPRS;++r) if (r!=4 && r!=5) crash_dump(names_of[r],last.regs.gpr[r],0x20,0x100);
    crash_dump("frame",last.regs.gpr[GUEST_RBP],0x1c0,0x200);
    static uint64_t shown_from, shown_to; /* two workers often hang at the same place */
    if (low>=shown_from && high<shown_to) return;
    shown_from=(low-0xa00) & ~UINT64_C(63); shown_to=high+0x500;
    crash_code_rows("CODEW",shown_from,shown_to);
    for (int d=1;d<first->depth && d<4;++d)
        if (!(first->frames[d]>>32) && first->frames[d]>=0x500) crash_code_rows("CODEW",(first->frames[d]-0x400) & ~UINT64_C(63),first->frames[d]+0x140);
}
/* Asks the threads (all, or only the main and the render thread) and prints them, those at the same place together.
 * `code`: also the code around every new place. */
static void report_threads(int all, int code) {
    static uint64_t shown[600]; static unsigned shown_count;
    memset(thread_stacks,0,sizeof(thread_stacks));
    atomic_store(&thread_stack_count,0);
    atomic_store(&short_stacks,1);
    DIR *tasks=opendir("/proc/self/task");
    for (struct dirent *e; tasks && (e=readdir(tasks));) {
        const pid_t tid=(pid_t)strtol(e->d_name,NULL,10);
        char path[64], name[32]="";
        if (tid<=0) continue;
        snprintf(path,sizeof(path),"/proc/self/task/%d/comm",(int)tid);
        FILE *f=fopen(path,"r");
        if (f) { if (!fgets(name,sizeof(name),f)) name[0]=0; fclose(f); }
        name[strcspn(name,"\n")]=0;
        if (all || !strcmp(name,"MainThread") || !strcmp(name,"CRenderThread")) syscall(SYS_tgkill,getpid(),tid,SIGUSR2);
    }
    if (tasks) closedir(tasks);
    struct timespec pause={0,400000000}; nanosleep(&pause,NULL);
    atomic_store(&short_stacks,0);
    unsigned count=atomic_load(&thread_stack_count);
    if (count>STACKS) count=STACKS;
    static char done[STACKS]; memset(done,0,sizeof(done));
    for (unsigned i=0;i<count;++i) {
        const ThreadStack *s=&thread_stacks[i];
        if (done[i] || !atomic_load(&s->ready)) continue;
        printf("Thread");
        for (unsigned k=i;k<count;++k) {
            if (done[k] || !atomic_load(&thread_stacks[k].ready) || !same_place(s,&thread_stacks[k])) continue;
            done[k]=1; printf(" %s",thread_stacks[k].name);
        }
        printf(": %s",function_name(s->function));
        if (s->function) printf("(%llx,%llx,%llx,%llx)",(unsigned long long)s->args[0],(unsigned long long)s->args[1],(unsigned long long)s->args[2],(unsigned long long)s->args[3]);
        printf(" at");
        for (int d=0;d<s->depth;++d) { if (s->frames[d]>>32) printf(" -"); else printf(" %llx",(unsigned long long)s->frames[d]); }
        printf("\n");
    }
    fflush(stdout);
    if (!code) return;
    static ThreadStack busy[6]; int busy_count=0;
    for (unsigned i=0;i<count && busy_count<6;++i)
        if (atomic_load(&thread_stacks[i].ready) && !thread_stacks[i].function && !(thread_stacks[i].frames[0]>>32)) busy[busy_count++]=thread_stacks[i];
    for (int important=1;important>=0;--important) for (unsigned i=0;i<count;++i) {
        const ThreadStack *s=&thread_stacks[i];
        if (!atomic_load(&s->ready) || important!=(!strcmp(s->name,"MainThread") || !strcmp(s->name,"CRenderThread"))) continue;
        for (int d=0;d<s->depth;++d) {
            const uint64_t from=(s->frames[d]-0x180) & ~UINT64_C(63);
            if (s->frames[d]>>32 || s->frames[d]<0x180 || from+576>=0x5120000) continue; /* the game, not its libraries */
            unsigned k=0;
            while (k<shown_count && shown[k]!=from) ++k;
            if (k<shown_count || shown_count>=600) continue;
            shown[shown_count++]=from;
            crash_code_rows(important ? "CODEW" : "CODE64",from,from+576);
        }
    }
    for (int i=0;i<busy_count;++i) report_spinning(&busy[i]);
}
static void thread_dump(int sig, siginfo_t *info, void *context) {
    (void)sig; (void)info;
    const int saved=errno;
    if (atomic_load(&short_stacks)) short_stack(context); else dump_frames(context);
    errno=saved;
}
/* How much missing data the game used since the last call, and where most. */
static void report_missing_use(uint64_t frames) {
    enum { PLACES=4096, SHOWN=8 };
    static uint64_t last[PLACES], at[PLACES], used[PLACES];
    unsigned count=0; uint64_t all=0, rip, total;
    for (unsigned i=0;i<PLACES && guest_cpu_null_place(i,&rip,&total);++i) {
        const uint64_t now=total-last[i];
        last[i]=total;
        if (!now) continue;
        all+=now;
        unsigned k=0;
        while (k<count && at[k]!=rip) ++k;
        if (k==count) { at[count]=rip; used[count++]=0; }
        used[k]+=now;
    }
    if (!all) return;
    printf("Status: missing data used %llu times (%.0f per frame) at %u places, most at",(unsigned long long)all,
           (double)all/(double)(frames ? frames : 1),count);
    for (int n=0;n<SHOWN;++n) {
        unsigned most=0;
        for (unsigned k=1;k<count;++k) if (used[k]>used[most]) most=k;
        if (!used[most]) break;
        printf(" %llx x%llu",(unsigned long long)(at[most]-(uint64_t)(uintptr_t)image),(unsigned long long)used[most]);
        used[most]=0;
    }
    printf("\n");
}
/* The threads that used the processor most since the last call, in percent of one core, and the memory of the game. */
static void report_load(int step) {
    enum { THREADS=512, SHOWN=8 };
    static struct { int tid; uint64_t ticks; } last[THREADS];
    static struct { char name[32]; double percent; } now[THREADS];
    unsigned count=0; double all=0;
    const double hertz=(double)sysconf(_SC_CLK_TCK);
    DIR *tasks=opendir("/proc/self/task");
    for (struct dirent *e; tasks && (e=readdir(tasks));) {
        const int tid=(int)strtol(e->d_name,NULL,10);
        char path[64], text[512]; unsigned long long user=0, system=0;
        if (tid<=0) continue;
        snprintf(path,sizeof(path),"/proc/self/task/%d/stat",tid);
        FILE *f=fopen(path,"r");
        if (!f) continue;
        const size_t length=fread(text,1,sizeof(text)-1,f);
        fclose(f);
        text[length]=0;
        char *open=strchr(text,'('), *close=strrchr(text,')'); /* names may hold spaces */
        if (!open || !close || sscanf(close+1," %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu",&user,&system)!=2) continue;
        *close=0;
        unsigned k=0;
        while (k<THREADS && last[k].tid && last[k].tid!=tid) ++k;
        if (k==THREADS) continue;
        const uint64_t ticks=user+system, before=last[k].tid==tid ? last[k].ticks : 0;
        last[k].tid=tid; last[k].ticks=ticks;
        if (ticks<=before || count==THREADS) continue;
        snprintf(now[count].name,sizeof(now[count].name),"%s",open+1);
        now[count].percent=(double)(ticks-before)*100/hertz/step;
        all+=now[count++].percent;
    }
    if (tasks) closedir(tasks);
    long memory=0, swapped=0; char text[128];
    FILE *f=fopen("/proc/self/status","r");
    while (f && fgets(text,sizeof(text),f)) { sscanf(text,"VmRSS: %ld",&memory); sscanf(text,"VmSwap: %ld",&swapped); }
    if (f) fclose(f);
    /* Pages the phone had taken away and the game needed again: every one of them stops a thread for a moment. */
    static unsigned long long fetched_before; unsigned long long fetched=0; char all_text[1024];
    f=fopen("/proc/self/stat","r");
    if (f) {
        const size_t length=fread(all_text,1,sizeof(all_text)-1,f);
        fclose(f);
        all_text[length]=0;
        char *close=strrchr(all_text,')');
        if (!close || sscanf(close+1," %*c %*d %*d %*d %*d %*d %*u %*u %*u %llu",&fetched)!=1) fetched=0;
    }
    const double back=fetched>=fetched_before ? (double)(fetched-fetched_before)/step : 0;
    fetched_before=fetched;
    /* The graphics memory of the game may be in a file (runtime_memory.c). What the game changes there goes to storage
     * again and again, and a page that is on its way makes the next write to it wait: how much that is. */
    static unsigned long long stored_before[2]; unsigned long long stored[2]={0,0}; double rate[2];
    f=fopen("/proc/self/io","r");
    while (f && fgets(text,sizeof(text),f)) { sscanf(text,"read_bytes: %llu",&stored[0]); sscanf(text,"write_bytes: %llu",&stored[1]); }
    if (f) fclose(f);
    for (int n=0;n<2;++n) {
        rate[n]=stored[n]>=stored_before[n] ? (double)(stored[n]-stored_before[n])/step/1048576 : 0;
        stored_before[n]=stored[n];
    }
    long left=0;
    f=fopen("/proc/meminfo","r");
    while (f && !left && fgets(text,sizeof(text),f)) sscanf(text,"MemAvailable: %ld",&left);
    if (f) fclose(f);
    printf("Status: storage %.1f MiB/s read and %.1f MiB/s written, %ld MiB of memory left on the phone\n",rate[0],rate[1],left/1024);
    printf("Status: game memory %ld MiB and %ld MiB swapped, %.0f pages/s fetched back, processor %.0f%%:",memory/1024,swapped/1024,back,all);
    for (int n=0;n<SHOWN;++n) {
        unsigned most=0;
        for (unsigned k=1;k<count;++k) if (now[k].percent>now[most].percent) most=k;
        if (!count || now[most].percent<1) break;
        printf("%s %s %.0f%%",n ? "," : "",now[most].name,now[most].percent);
        now[most].percent=0;
    }
    printf("\n");
}
/* What the memory of the game is used for: the mappings of the process added up by name, the largest ones. Memory of
 * the graphics driver is not in there (the renderer has a line of its own). */
static void report_memory_kinds(void) {
    enum { KINDS=256, SHOWN=14 };
    static struct { char name[48]; uint64_t here, swapped; } kinds[KINDS];
    unsigned count=0, current=0; char line[600];
    FILE *f=fopen("/proc/self/smaps","r");
    if (!f) return;
    while (fgets(line,sizeof(line),f)) {
        unsigned long long value; char *at=line;
        if (sscanf(line,"Pss: %llu",&value)==1) { if (count) kinds[current].here+=value; continue; }
        if (sscanf(line,"SwapPss: %llu",&value)==1) { if (count) kinds[current].swapped+=value; continue; }
        if (!(*line>='0' && *line<='9') && !(*line>='a' && *line<='f')) continue;
        /* address, protection, offset, device, inode, name */
        for (int field=0;field<5 && *at;++field) { at+=strcspn(at," \n"); at+=strspn(at," "); }
        at[strcspn(at,"\n")]=0;
        char *deleted=strstr(at," (deleted)"), *slash=strrchr(at,'/');
        if (deleted) *deleted=0;
        if (*at=='/' && slash) at=slash+1;
        char name[48];
        snprintf(name,sizeof(name),"%.47s",*at ? at : "unnamed");
        for (size_t length=strlen(name);length>1 && ((name[length-1]>='0' && name[length-1]<='9') || name[length-1]==']');) name[--length]=0; /* thread numbers */
        for (current=0;current<count && strcmp(kinds[current].name,name);) ++current;
        if (current<count) continue;
        if (count==KINDS) { current=KINDS-1; continue; }
        memcpy(kinds[count].name,name,sizeof(name)); kinds[count].here=kinds[count].swapped=0;
        ++count;
    }
    fclose(f);
    printf("Status: memory by use, MiB (+ swapped):");
    for (int n=0;n<SHOWN;++n) {
        unsigned most=0;
        for (unsigned k=1;k<count;++k) if (kinds[k].here+kinds[k].swapped>kinds[most].here+kinds[most].swapped) most=k;
        if (!count || kinds[most].here+kinds[most].swapped<2048) break;
        printf("%s %s %llu (+%llu)",n ? "," : "",kinds[most].name,(unsigned long long)(kinds[most].here>>10),(unsigned long long)(kinds[most].swapped>>10));
        kinds[most].here=kinds[most].swapped=0;
    }
    printf("\n");
}
/* Every 10 seconds a line that tells a loading game from a waiting or a stuck one. When the game reads nothing for
 * a while, also where its threads are. */
/* Once a second: a match that shows no picture for three seconds, and where its main thread is then. */
static void look_for_freeze(void) {
    static uint64_t shown; static int still, helped;
    const uint64_t now=gow3gpu_flip_count();
    if (now!=shown || !now || !runtime_wwe2k23_in_match()) {
        if (helped && now!=shown) { printf("2K23 freeze: the game goes on\n"); fflush(stdout); }
        shown=now; still=helped=0;
        return;
    }
    if (++still<3 || still>60) return;
    int main_thread=0;
    DIR *tasks=opendir("/proc/self/task");
    for (struct dirent *e; tasks && !main_thread && (e=readdir(tasks));) {
        const int tid=(int)strtol(e->d_name,NULL,10);
        char path[64], name[32]="";
        if (tid<=0) continue;
        snprintf(path,sizeof(path),"/proc/self/task/%d/comm",tid);
        FILE *f=fopen(path,"r");
        if (f) { if (!fgets(name,sizeof(name),f)) name[0]=0; fclose(f); }
        name[strcspn(name,"\n")]=0;
        if (!strcmp(name,"MainThread")) main_thread=tid;
    }
    if (tasks) closedir(tasks);
    if (!main_thread) return;
    memset(&thread_stacks[0],0,sizeof(thread_stacks[0]));
    atomic_store(&thread_stack_count,0);
    atomic_store(&short_stacks,1);
    syscall(SYS_tgkill,getpid(),main_thread,SIGUSR2);
    struct timespec pause={0,100000000}; nanosleep(&pause,NULL);
    atomic_store(&short_stacks,0);
    const ThreadStack *s=&thread_stacks[0];
    if (!atomic_load(&s->ready) || s->tid!=main_thread || !s->function || s->depth<2 || gow3gpu_flip_count()!=now) return;
    helped|=runtime_wwe2k23_stuck(s->frames[0],s->frames[1],s->args[0],s->args[1]);
}
static void *status_thread(void *unused) {
    (void)unused;
    prctl(PR_SET_NAME,(unsigned long)"StatusLines",0,0,0);
    enum { STEP=10, QUIET=3, REPORTS=3 };
    uint64_t last_frames=0, last_reads=0, last_bytes=0;
    unsigned quiet=0, reports=0, slow=0, frozen=0;
    for (unsigned seconds=STEP;;seconds+=STEP) {
        for (int second=0;second<STEP;++second) {
            for (struct timespec left={1,0}; nanosleep(&left,&left) && errno==EINTR;) {}
            look_for_freeze();
        }
        uint64_t count, bytes; runtime_file_totals(&count,&bytes);
        const uint64_t frames=gow3gpu_flip_count();
        char pressed[160]; runtime_pad_presses(pressed,sizeof(pressed));
        printf("Status: %u s, %.1f frames per second (%llu shown), read %llu MiB (+%.1f), %llu reads (+%llu)%s%s\n",seconds,
            (double)(frames-last_frames)/STEP,(unsigned long long)frames,(unsigned long long)(bytes>>20),
            (double)(bytes-last_bytes)/1048576.0,(unsigned long long)count,(unsigned long long)(count-last_reads),
            *pressed ? ", pressed:" : "",pressed);
        {   /* heat: how often idle game threads slept instead of yielding again (runtime_idle_yield) */
            static unsigned long long rests_before; const unsigned long long rests=runtime_idle_rests();
            if (rests!=rests_before) printf("Heat: idle game threads slept %.0f times/s instead of spinning\n",(double)(rests-rests_before)/STEP);
            rests_before=rests;
        }
        report_missing_use(frames-last_frames);
        const int known=runtime_wwe2k23_status();
        report_load(STEP);
        if (seconds%60==30) report_memory_kinds();
        fflush(stdout);
        /* Slow: where the two most important threads are, a few times. */
        if (!known && frames>last_frames && frames-last_frames<15*STEP && slow<12 && seconds>=30) { ++slow; report_threads(0,0); }
        /* Music goes on during a stuck loading: that is less than 1 MiB. */
        quiet=bytes-last_bytes<(1u<<20) ? quiet+1 : 0;
        /* No picture at all while there were some before: the game is frozen. Where every thread is, and who has the
         * locks; then those that wait on a condition look again. */
        frozen=frames && frames==last_frames ? frozen+1 : 0;
        last_frames=frames; last_reads=count; last_bytes=bytes;
        if (frozen && frozen<=3) {
            printf("Status: FROZEN, no picture for %u s, the threads of the game:\n",frozen*STEP);
            report_threads(1,frozen==1);
            runtime_rwlock_waiting();
            printf("Status: %u waiting threads of the game woken\n",runtime_cond_wake_all());
            fflush(stdout);
            continue;
        }
        /* In a match nothing is read for minutes. The question stops every thread for a moment (a signal): on 2026-12-25
         * a match froze within two seconds of one. So a game that is known to go on is not asked. */
        if (known==1) continue;
        if (quiet!=QUIET || reports>=REPORTS) continue;
        printf("Status: nothing loaded for %d s, the threads of the game:\n",QUIET*STEP);
        report_threads(1,1);
        report_threads(0,!reports++);
    }
    return NULL;
}
static void watchdog(int sig, siginfo_t *info, void *context) {
    (void)info;
    const char head[]="STOP: watchdog timeout; thread stacks:\n";
    { ssize_t written_=write(2,head,sizeof(head)-1); (void)written_; }
    dump_frames(context);
    int dir=open("/proc/self/task",O_RDONLY|O_DIRECTORY);
    char buffer[4096];
    long n;
    pid_t self=gettid();
    while (dir>=0 && (n=syscall(SYS_getdents64,dir,buffer,sizeof(buffer)))>0)
        for (long at=0; at<n;) {
            struct { uint64_t ino; int64_t off; unsigned short reclen; unsigned char type; char name[]; } *d=(void *)(buffer+at);
            pid_t tid=(pid_t)strtol(d->name,NULL,10);
            if (tid>0 && tid!=self) { syscall(SYS_tgkill,getpid(),tid,SIGUSR2); usleep(20000); }
            at+=d->reclen;
        }
    usleep(100000);
    _exit(128 + sig);
}
#endif
/* param.sfo lookup: string or integer value of key, 0 when absent. */
static int sfo_value(const char *path, const char *key, char *text, size_t text_size, uint32_t *number) {
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    unsigned char data[65536];
    size_t n=fread(data,1,sizeof(data),f); fclose(f);
    if (n<20 || memcmp(data,"\0PSF",4)) return 0;
    uint32_t keys, values, count;
    memcpy(&keys,data+8,4); memcpy(&values,data+12,4); memcpy(&count,data+16,4);
    for (uint32_t i=0;i<count && 20+i*16+16<=n;++i) {
        const unsigned char *e=data+20+i*16;
        uint16_t key_offset, format; uint32_t length, offset;
        memcpy(&key_offset,e,2); memcpy(&format,e+2,2); memcpy(&length,e+4,4); memcpy(&offset,e+12,4);
        if (keys+key_offset>=n || values+offset+length>n || strcmp((const char *)data+keys+key_offset,key)) continue;
        if (format==0x0404 && number && length>=4) { memcpy(number,data+values+offset,4); return 1; }
        if (text && text_size) {
            size_t copy=length<text_size-1 ? length : text_size-1;
            memcpy(text,data+values+offset,copy); text[copy]=0;
        }
        return 1;
    }
    return 0;
}
static int mapped(Segment *segments, uint64_t count, uint64_t address, uint64_t bytes) {
    for (uint64_t i = 0; i < count; ++i)
        if (address >= segments[i].address && bytes <= segments[i].size &&
            address - segments[i].address <= segments[i].size - bytes) return 1;
    return 0;
}
/* The guest main thread's stack, at least. */
#define MAIN_STACK (8u*1024*1024)
#define MIB (UINT64_C(1024)*1024)
static const unsigned char *in_image(uint64_t address, uint64_t image_size, uint64_t bytes) {
    const uint64_t offset=address-(uintptr_t)image;
    return address>=(uintptr_t)image && offset<=image_size && bytes<=image_size-offset ? image+offset : NULL;
}
/* What the game's process parameters ask of the system: the memory split and the main thread's
 * stack (returned). Their pointers are relocated by now. Layout and limits as in shadPS4. */
static size_t process_parameters(uint64_t procparam, uint64_t image_size) {
    uint64_t param[9]={0}, memory[7]={0}, flexible=448*MIB, total=5248*MIB;
    size_t stack=MAIN_STACK;
    const unsigned char *p=in_image((uintptr_t)image+procparam,image_size,sizeof(param));
    if (!procparam || !p) return stack;
    memcpy(param,p,sizeof(param)); /* size, magic and count, SDK, 2 names, priority, stack, libc, memory */
    if ((uint32_t)param[1]!=UINT32_C(0x4942524f)) return stack; /* "ORBI" */
    if (param[0]>=56 && (p=in_image(param[6],image_size,4))) {
        uint32_t wanted;
        memcpy(&wanted,p,4);
        if (wanted>stack && wanted<=64*MIB) stack=wanted;
    }
    if (param[0]>=72 && (p=in_image(param[8],image_size,8))) {
        memcpy(memory,p,8);
        const uint64_t bytes=memory[0]<sizeof(memory) ? memory[0] : sizeof(memory);
        if ((p=in_image(param[8],image_size,bytes))) memcpy(memory,p,bytes);
        uint64_t wanted;
        if ((p=in_image(memory[2],image_size,8))) {
            memcpy(&wanted,p,8);
            if (wanted<=448*MIB && !(wanted%16384)) flexible=wanted;
        }
        /* Before SDK 5.00 the last 128 MiB went only to games that said they knew about them. */
        if ((uint32_t)param[2]<UINT32_C(0x05000000) && (!(p=in_image(memory[5],image_size,1)) || *p!=1)) total-=128*MIB;
    }
    runtime_memory_configure(flexible,total);
    return stack;
}
/* Lists every import the game would stop at (or get 0 from), before it runs. */
static uint64_t report_missing(const Reloc *relocs, uint64_t nr, int native_libc, const uint64_t *bindings) {
    unsigned char *checked=calloc(import_count ? import_count : 1,1);
    if (!checked) fail("allocation failed");
    uint64_t missing=0;
    for (uint64_t i=0;i<nr;++i) {
        uint64_t index=relocs[i].value;
        if (!relocs[i].kind || checked[index]) continue;
        checked[index]=1;
        if (runtime_resolve(names[index],relocs[i].kind==2) || (native_libc && bindings[index])) continue;
        printf("MISSING: %s (%s)%s\n",names[index],runtime_import_name(names[index]),relocs[i].kind==2 ? " [data]" : "");
        ++missing;
    }
    free(checked);
    printf("Imports: %" PRIu64 " missing\n",missing);
    return missing;
}
extern ABI float gow3_orbs_gain(void *player, float requested);
extern void gow3_orbs_status(int supported);
extern uintptr_t gow3_cheat_flag(unsigned id);
extern uintptr_t gow3_actor_slots_address(void);
extern void gow3_actor_status(int supported);
extern void gow3_cheat_status(unsigned id);
extern uintptr_t gow3_damage_multiplier(int taken);
extern uintptr_t gow3_orb_pickup_multiplier(unsigned kind);
extern void gow3_stat_multipliers_status(int damage, int orb_pickup);

/* The hook installers write x86-64 machine-code stubs into the image; they only apply when the
 * guest runs on the host CPU. Under the JIT this needs guest_cpu_hook (not wired yet), so they
 * are compiled out there (their calls below are gated the same way). */
#if defined(GUEST_CPU_NATIVE)
static void install_cheats(const char *app0, Segment *segments, uint64_t count, uint64_t size) {
    char path[4096], serial[32] = "", version[32] = "";
    snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", app0 ? app0 : ".");
    sfo_value(path, "TITLE_ID", serial, sizeof(serial), NULL);
    sfo_value(path, "APP_VER", version, sizeof(version), NULL);
    if (strcmp(serial, "CUSA01623") || strcmp(version, "01.02")) return;
    const char *names[] = {"health", "magic", "item meter", "Rage of Sparta", "red orbs",
                           "Very Hard unlock", "infinite double jumps"};
    for (unsigned id = 0; id < GOW3_CHEAT_COUNT; ++id) {
        int valid = 1;
        for (unsigned i = 0; i < GOW3_CHEAT_HOOK_COUNT; ++i) {
            const Gow3CheatHook *hook = &gow3_cheat_hooks[i];
            if (hook->id != id) continue;
            if (hook->offset > size || hook->length > size - hook->offset ||
                !mapped(segments, count, hook->offset, hook->length) ||
                !gow3_cheat_signature_match(hook, image + hook->offset, size - hook->offset)) valid = 0;
        }
        if (!valid) {
            printf("Cheats: %s unavailable (code signature mismatch)\n", names[id]);
            continue;
        }
        unsigned char *stubs = allocate(page_size);
        int32_t relative[GOW3_CHEAT_HOOK_COUNT] = {0};
        for (unsigned i = 0; i < GOW3_CHEAT_HOOK_COUNT; ++i) {
            const Gow3CheatHook *hook = &gow3_cheat_hooks[i];
            if (hook->id != id) continue;
            unsigned char *stub = stubs + i * 256;
            int64_t delta = (int64_t)(uintptr_t)stub - (int64_t)(uintptr_t)(image + hook->offset + 5);
            if (delta < INT32_MIN || delta > INT32_MAX) { valid = 0; break; }
            relative[i] = (int32_t)delta;
            gow3_cheat_build_stub(stub, hook, gow3_cheat_flag(id),
                                 (uintptr_t)(image + hook->offset + hook->length));
        }
        if (!valid) {
            printf("Cheats: %s unavailable (hook outside relative-jump range)\n", names[id]);
            continue;
        }
        protect(stubs, page_size, 5);
        for (unsigned i = 0; i < GOW3_CHEAT_HOOK_COUNT; ++i) {
            const Gow3CheatHook *hook = &gow3_cheat_hooks[i];
            if (hook->id != id) continue;
            image[hook->offset] = 0xe9;
            memcpy(image + hook->offset + 1, &relative[i], 4);
            memset(image + hook->offset + 5, 0x90, hook->length - 5);
        }
        gow3_cheat_status(id);
        printf("Cheats: %s ready (live toggle, initially disabled unless saved)\n", names[id]);
    }
}

/* Damage hook for the enemy health bar (src/actor_hook.h). Always
 * installed when the code matches: it only records values; the overlay decides what to show. */
static void install_actor_watch(const char *app0, Segment *segments, uint64_t count, uint64_t size) {
    char path[4096], serial[32] = "", version[32] = "";
    snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", app0 ? app0 : ".");
    sfo_value(path, "TITLE_ID", serial, sizeof(serial), NULL);
    sfo_value(path, "APP_VER", version, sizeof(version), NULL);
    const uint64_t at = GOW3_ACTOR_HOOK_OFFSET;
    if (strcmp(serial, "CUSA01623") || strcmp(version, "01.02") || at > size ||
        !mapped(segments, count, at, GOW3_ACTOR_HOOK_LENGTH) ||
        !gow3_actor_signature_match(image + at, size - at)) {
        printf("Health display: unavailable (game version or code signature mismatch)\n");
        return;
    }
    unsigned char *stub = allocate(page_size);
    const int64_t delta = (int64_t)(uintptr_t)stub - (int64_t)(uintptr_t)(image + at + 5);
    if (delta < INT32_MIN || delta > INT32_MAX) {
        printf("Health display: unavailable (hook outside relative-jump range)\n");
        return;
    }
    gow3_actor_build_stub(stub, gow3_actor_slots_address(), (uintptr_t)(image + at + GOW3_ACTOR_HOOK_LENGTH));
    protect(stub, page_size, 5);
    const int32_t relative = (int32_t)delta;
    image[at] = 0xe9;
    memcpy(image + at + 1, &relative, 4);
    memset(image + at + 5, 0x90, GOW3_ACTOR_HOOK_LENGTH - 5);
    gow3_actor_status(1);
    printf("Health display: damage hook ready (enemy health bar in the menu)\n");
}

static void install_orb_multiplier(const char *app0, Segment *segments, uint64_t count,
                                   uint64_t size) {
    char path[4096], serial[32] = "", version[32] = "";
    snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", app0 ? app0 : ".");
    sfo_value(path, "TITLE_ID", serial, sizeof(serial), NULL);
    sfo_value(path, "APP_VER", version, sizeof(version), NULL);
    if (strcmp(serial, "CUSA01623") || strcmp(version, "01.02") ||
        !gow3_orb_signatures_match(image, size)) {
        printf("Red orbs: multiplier unavailable (game version or gain signatures mismatch)\n");
        return;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (!mapped(segments, count, gow3_orb_calls[i], 5)) return;
    }
    /* SysV call sites: preserve the receiver across the helper, then tail-call the original
     * setter. Its cap and upgrade notifications remain in the game's own code. */
    unsigned char *stub = allocate(page_size);
    uintptr_t helper = (uintptr_t)gow3_orbs_gain, setter = (uintptr_t)(image + 0x6a9f0);
    unsigned char code[26];
    gow3_orb_build_stub(code, helper, setter);
    int32_t displacements[3];
    for (unsigned i = 0; i < 3; ++i) {
        int64_t delta = (int64_t)(uintptr_t)stub - (int64_t)(uintptr_t)(image + gow3_orb_calls[i] + 5);
        if (delta < INT32_MIN || delta > INT32_MAX) {
            printf("Red orbs: multiplier unavailable (hook outside relative-call range)\n");
            return;
        }
        displacements[i] = (int32_t)delta;
    }
    memcpy(stub, code, sizeof(code));
    protect(stub, page_size, 5);
    for (unsigned i = 0; i < 3; ++i)
        memcpy(image + gow3_orb_calls[i] + 1, &displacements[i], 4);
    gow3_orbs_status(1);
    printf("Red orbs: live multiplier ready (3 validated gain paths, 0.1x to 100x)\n");
}
/* Writes a jump from image+at to `stub`; the rest of the replaced bytes become nops (the stub
 * replays them). 0 when the stub is out of relative-jump range. */
static int install_jump(uint64_t at, unsigned length, unsigned char *stub) {
    const int64_t delta = (int64_t)(uintptr_t)stub - (int64_t)(uintptr_t)(image + at + 5);
    if (delta < INT32_MIN || delta > INT32_MAX) return 0;
    const int32_t relative = (int32_t)delta;
    image[at] = 0xe9;
    memcpy(image + at + 1, &relative, 4);
    memset(image + at + 5, 0x90, length - 5);
    return 1;
}

/* Damage dealt/taken and green/blue/gold orb multipliers (src/damage_hook.h, src/orb_hook.h):
 * the stubs read the menu's floats directly, so changes apply on the next hit or pickup. */
static void install_stat_multipliers(const char *app0, Segment *segments, uint64_t count, uint64_t size) {
    char path[4096], serial[32] = "", version[32] = "";
    snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", app0 ? app0 : ".");
    sfo_value(path, "TITLE_ID", serial, sizeof(serial), NULL);
    sfo_value(path, "APP_VER", version, sizeof(version), NULL);
    const int game = !strcmp(serial, "CUSA01623") && !strcmp(version, "01.02");
    const uint64_t damage_at = GOW3_DAMAGE_HOOK_OFFSET, pickup_at = GOW3_ORB_PICKUP_OFFSET;
    int damage = game && damage_at < size && mapped(segments, count, damage_at, GOW3_DAMAGE_HOOK_LENGTH) &&
                 gow3_damage_signature_match(image + damage_at, size - damage_at);
    int pickup = game && pickup_at < size && mapped(segments, count, pickup_at, GOW3_ORB_PICKUP_LENGTH) &&
                 gow3_orb_pickup_signature_match(image + pickup_at, size - pickup_at);
    unsigned char *stubs = damage || pickup ? allocate(page_size) : NULL;
    if (damage) {
        gow3_damage_build_stub(stubs, gow3_damage_multiplier(1), gow3_damage_multiplier(0),
                               (uintptr_t)(image + damage_at + GOW3_DAMAGE_HOOK_LENGTH));
    }
    if (pickup) {
        gow3_orb_pickup_build_stub(stubs + 256, gow3_orb_pickup_multiplier(0), gow3_orb_pickup_multiplier(1),
                                   gow3_orb_pickup_multiplier(2),
                                   (uintptr_t)(image + pickup_at + GOW3_ORB_PICKUP_LENGTH));
    }
    if (stubs) protect(stubs, page_size, 5);
    damage = damage && install_jump(damage_at, GOW3_DAMAGE_HOOK_LENGTH, stubs);
    pickup = pickup && install_jump(pickup_at, GOW3_ORB_PICKUP_LENGTH, stubs + 256);
    gow3_stat_multipliers_status(damage, pickup);
    printf("Multipliers: damage %s, green/blue/gold orbs %s\n", damage ? "ready" : "unavailable",
           pickup ? "ready" : "unavailable");
}
/* G3PATCH2 (patches.py): the patches' image base, then byte writes at image offsets, applied
 * after relocation. A write may replace a whole base-relative pointer slot (60/90 FPS++ swap
 * function pointers): the patch holds the address at the patches' base, rebased here. */
#endif

static void apply_patches(const char *path, Segment *segments, uint64_t ns, const Reloc *relocs, uint64_t nr) {
    FILE *f=fopen(path,"rb");
    char magic[8];
    if (!f || fread(magic,1,8,f)!=8 || memcmp(magic,"G3PATCH2",8)) fail("invalid patch file");
    uint64_t base=read64(f), count=read64(f), bytes=0, rebased=0;
    unsigned char data[4096];
    for (uint64_t i=0;i<count;++i) {
        uint64_t offset=read64(f), length=read64(f);
        if (!length || length>sizeof(data) || !mapped(segments,ns,offset,length) || fread(data,1,length,f)!=length)
            fail("bad patch entry");
        uint64_t slots[sizeof(data)/8]; size_t nslots=0;
        for (uint64_t r=0;r<nr;++r) {
            if (!(relocs[r].target<offset+length && offset<relocs[r].target+8)) continue;
            uint64_t target=relocs[r].target, value;
            if (relocs[r].kind || target<offset || target+8>offset+length) fail("patch overlaps a relocation");
            memcpy(&value,data+(target-offset),8);
            if (value<base || !mapped(segments,ns,value-base,1)) fail("patch writes a pointer outside the image");
            slots[nslots++]=target;
        }
        memcpy(image+offset,data,length);
        for (size_t s=0;s<nslots;++s) {
            uint64_t value;
            memcpy(&value,image+slots[s],8);
            value=(uint64_t)(uintptr_t)image+(value-base);
            memcpy(image+slots[s],&value,8);
        }
        rebased+=nslots;
        bytes+=length;
    }
    if (fgetc(f)!=EOF) fail("trailing data in patch file");
    fclose(f);
    printf("Patches: %" PRIu64 " writes, %" PRIu64 " bytes applied, %" PRIu64 " pointers rebased\n",count,bytes,rebased);
}
/* Restarts the game through run.sh (the settings menu: a new render resolution is a patch
 * applied at start). Descriptors are closed first so the old GPU device and its memory are
 * released before the new process opens its own. */
void runtime_restart(void) {
    fflush(NULL);
#ifdef _WIN32
    /* run.py sets GOW3_RESTART_COMMAND: the launch command line, started again (new patches). */
    const char *command=getenv("GOW3_RESTART_COMMAND");
    puts("Runtime: restarting through run.py");
    if (!command || !*command) { fputs("runtime_restart: GOW3_RESTART_COMMAND is not set\n",stderr); _exit(1); }
    char *line=_strdup(command);
    /* Same output handles: a launcher reading the game's log keeps reading the new launch. */
    STARTUPINFOA startup={.cb=sizeof(startup),.dwFlags=STARTF_USESTDHANDLES,
                          .hStdInput=GetStdHandle(STD_INPUT_HANDLE),.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE),
                          .hStdError=GetStdHandle(STD_ERROR_HANDLE)};
    PROCESS_INFORMATION process;
    if (!line || !CreateProcessA(NULL,line,NULL,NULL,TRUE,0,NULL,NULL,&startup,&process)) {
        fprintf(stderr,"runtime_restart: CreateProcess failed (%lu)\n",GetLastError()); _exit(1);
    }
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    /* The new launch waits for this process's GPU device to go away (run.py --after). */
    TerminateProcess(GetCurrentProcess(),0);
#else
    puts("Runtime: restarting through run.sh");
#ifdef __ANDROID__
    // close_range is blocked by Android seccomp on supported devices.
    long max_fd = sysconf(_SC_OPEN_MAX);
    for (int fd = 3; fd < (max_fd > 0 ? max_fd : 65536); ++fd) close(fd);
    const char* runner = getenv("GOW3_BIONIC_RUNNER");
    if (runner && *runner) execl("/system/bin/sh", "sh", runner, "game", (char*)NULL);
#else
    syscall(SYS_close_range, 3u, ~0u, 0u);
    execlp("bash", "bash", "run.sh", (char *)NULL);
#endif
    perror("runtime_restart: exec");
    _exit(1);
#endif
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc==2 && !strcmp(argv[1],"--chip-normal")) { gow3_chip_full_speed(0); return 0; } /* run-bionic.sh: whatever a game that crashed left behind */
#ifdef __ANDROID__
    /* The launcher tracks the runner shell. Kill the native child too when the
       app stops/restarts that shell, including during an internal game restart. */
    pid_t parent = getppid();
    if (parent == 1 || prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent) {
        fputs("Bionic: launcher parent is unavailable\n", stderr);
        return 2;
    }
#endif
#ifndef _WIN32
    /* Keep host heap objects handed to the guest (thread handles, TLS) in the
       non-PIE brk heap, i.e. below 1 TiB: the guest packs pointers into 40 bits. */
#ifdef __ANDROID__
    // Scudo does not support glibc's brk-heap tunables. Guest code stores 40-bit pointers;
    // runtime_low_map remains responsible for allocations crossing the guest boundary.
    mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE);
#else
    mallopt(M_ARENA_MAX,1);
    mallopt(M_MMAP_THRESHOLD,32*1024*1024);
#endif
    /* The guest CPU allocates the memory the guest may hold pointers to through this (below
     * 1 TiB). No-op on x86-64 hosts (src/runtime_cpu.c). */
    guest_cpu_init(runtime_low_map);
#endif
    if (argc == 2 && !strcmp(argv[1], "--vulkan-only")) return vulkan_smoke();
#ifdef _WIN32
    /* The PS4 user range must stay free of host allocations (GPU driver, heaps), and the guest
     * TCB needs one of the 64 TEB TLS slots before DLLs (Vulkan drivers) take them. */
    runtime_memory_reserve();
    runtime_thread_tcb_offset();
#endif
    int cpu_only = 0, strict_imports = 0, check_imports = 0;
    unsigned timeout_seconds = 10;
    const char *content_profile=NULL, *app0=NULL, *user_dir=NULL, *patch_file=NULL;
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--cpu-only")) cpu_only = 1;
        else if (!strcmp(argv[i], "--strict-imports")) strict_imports = 1;
        else if (!strcmp(argv[i], "--check-imports")) check_imports = 1;
        else if (!strcmp(argv[i], "--content-profile") && i+1<argc) content_profile=argv[++i];
        else if (!strcmp(argv[i], "--app0") && i+1<argc) app0=argv[++i];
        else if (!strcmp(argv[i], "--user") && i+1<argc) user_dir=argv[++i];
        else if (!strcmp(argv[i], "--patches") && i+1<argc) patch_file=argv[++i];
        else if (!strcmp(argv[i], "--timeout") && i+1<argc) timeout_seconds=(unsigned)strtoul(argv[++i],NULL,10);
        else { fprintf(stderr, "Unknown option: %s\n", argv[i]); return 1; }
    }
    if (argc < 2) {
        fprintf(stderr, "Usage: %s boot.bin [--cpu-only] [--strict-imports] [--check-imports] [--content-profile file] [--app0 dir] [--user dir] [--patches file] [--timeout seconds] | --vulkan-only\n", argv[0]);
        return 1;
    }
    if (content_profile) {
        FILE *profile=fopen(content_profile,"rb");
        unsigned char data[28];
        if (!profile) fail("cannot open content profile");
        if (fread(data,1,sizeof(data),profile)!=sizeof(data) || fgetc(profile)!=EOF || memcmp(data,"G3CONT01",8)) fail("invalid content profile");
        fclose(profile);
        uint32_t values[5];
        for (unsigned i=0;i<5;++i) {
            unsigned char *p=data+8+i*4;
            values[i]=(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
        }
        runtime_content_configure(values);
    }
    if (app0) {
        runtime_file_configure(app0, user_dir ? user_dir : "user");
        char sfo[4096], id[16]="";
        snprintf(sfo,sizeof(sfo),"%s/sce_sys/param.sfo",app0);
        if (sfo_value(sfo,"INSTALL_DIR_SAVEDATA",id,sizeof(id),NULL) || sfo_value(sfo,"TITLE_ID",id,sizeof(id),NULL))
            runtime_savedata_configure(id);
        uint32_t attributes=0;
        sfo_value(sfo,"ATTRIBUTE",NULL,0,&attributes);
        runtime_common_configure(attributes);
    }
    gow3gpu_register_kernel();
#ifdef _WIN32
    SYSTEM_INFO system_info; GetSystemInfo(&system_info); page_size = system_info.dwPageSize;
    AddVectoredExceptionHandler(1, vectored_fault);
    SetUnhandledExceptionFilter(unhandled_fault);
    if (getenv("GOW3_STRICT_HANDLES")) {
        PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY strict={0};
        strict.RaiseExceptionOnInvalidHandleReference=1;
        strict.HandleExceptionsPermanentlyEnabled=1;
        if (!SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy,&strict,sizeof(strict)))
            fprintf(stderr,"GOW3_STRICT_HANDLES: policy not set (%lu)\n",GetLastError());
    }
    (void)timeout_seconds; /* no watchdog on Windows */
#else
    page_size = (size_t)sysconf(_SC_PAGESIZE);
    struct sigaction sa = {0}; sa.sa_sigaction = fault; sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGILL, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    Dl_info self_info;
    if (dladdr((void *)main,&self_info)) exe_base=(uintptr_t)self_info.dli_fbase;
    struct sigaction dump = {0}; dump.sa_sigaction = thread_dump; dump.sa_flags = SA_SIGINFO|SA_RESTART;
    sigemptyset(&dump.sa_mask); sigaction(SIGUSR2, &dump, NULL);
    struct sigaction alarm_action = {0}; alarm_action.sa_sigaction = watchdog; alarm_action.sa_flags = SA_SIGINFO;
    sigemptyset(&alarm_action.sa_mask); sigaction(SIGALRM, &alarm_action, NULL);
    alarm(timeout_seconds); /* 0 disables the watchdog */
#endif
    FILE *f = fopen(argv[1], "rb");
    if (!f) fail("cannot open boot file; run prepare.py first");
    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || (memcmp(magic, "G3PROBE1", 8) && memcmp(magic, "G3PROBE2", 8) && memcmp(magic,"G3PROBE3",8) && memcmp(magic,"G3PROBE4",8) && memcmp(magic,"G3PROBE5",8))) fail("bad boot file signature");
    uint64_t size = read64(f), entry = read64(f), ns = read64(f), nr = read64(f);
    import_count = read64(f);
    uint64_t capabilities = memcmp(magic, "G3PROBE1", 8) ? read64(f) : 0;
    if (capabilities > 1 && capabilities != 3) fail("unknown runtime capabilities");
    runtime_start(strict_imports ? 0 : capabilities);
    if (!size || size > 512*1024*1024 || entry >= size || !ns || ns > 512 || nr > 8000000 || import_count > 100000)
        fail("boot file limits exceeded");
    int multi=!memcmp(magic,"G3PROBE5",8);
    int linked=!memcmp(magic,"G3PROBE3",8) || !memcmp(magic,"G3PROBE4",8) || multi;
    int native_libc=linked && !strict_imports && (capabilities&1);
    uint64_t main_tls[4]={0};
    uint64_t nb=0,procparam=0;
    uint64_t *bindings=calloc(import_count ? import_count : 1,sizeof(*bindings));
    uint64_t *binding_kinds=calloc(import_count ? import_count : 1,sizeof(*binding_kinds));
    if (!bindings || !binding_kinds) fail("allocation failed");
    if (multi) {
        /* G3PROBE5: procparam, eboot TLS, module table, bindings (link_modules.py). */
        procparam=read64(f);
        for (int i=0;i<4;++i) main_tls[i]=read64(f);
        module_count=read64(f);
        if (!module_count || module_count>sizeof(modules)/sizeof(*modules)) fail("invalid module count");
        for (uint64_t m=0;m<module_count;++m) {
            LinkedModule *x=&modules[m];
            x->base=read64(f); x->size=read64(f); x->init=read64(f); x->tls_address=read64(f);
            x->tls_memsz=read64(f); x->tls_filesz=read64(f); x->tls_module=read64(f);
        }
        nb=read64(f);
    } else if (linked) {
        LinkedModule *x=&modules[0];
        module_count=1;
        x->base=read64(f); x->size=read64(f); x->init=read64(f);
        x->tls_address=read64(f); x->tls_memsz=read64(f); x->tls_filesz=read64(f); x->tls_module=2; nb=read64(f);
        procparam=read64(f);
        if (!memcmp(magic,"G3PROBE4",8)) for (int i=0;i<4;++i) main_tls[i]=read64(f);
    }
    if (linked) {
        if (main_tls[1]>main_tls[2] || main_tls[2]>1024*1024 || main_tls[0]>size ||
            main_tls[1]>size-main_tls[0] || (main_tls[3] & (main_tls[3]-1)) || main_tls[3]>4096)
            fail("invalid eboot TLS metadata");
        for (uint64_t m=0;m<module_count;++m) {
            LinkedModule *x=&modules[m];
            if (x->base>=size || !x->size || x->size>size-x->base || x->init<x->base || x->init-x->base>=x->size ||
                (x->tls_module && (x->tls_address>=size || x->tls_memsz>size-x->tls_address || x->tls_memsz>1024*1024 ||
                                   x->tls_filesz>x->tls_memsz || x->tls_module<2 || x->tls_module>=RUNTIME_TLS_MODULES)))
                fail("invalid linked module metadata");
        }
        if (nb>import_count) fail("invalid binding count");
        for (uint64_t i=0;i<nb;++i) {
            uint64_t index=read64(f),address=read64(f),kind=read64(f);
            int inside=0;
            for (uint64_t m=0;m<module_count;++m)
                if (address>=modules[m].base && address-modules[m].base<modules[m].size) inside=1;
            if (index>=import_count || !inside || (kind!=1 && kind!=2) || bindings[index]) fail("invalid native binding");
            bindings[index]=address; binding_kinds[index]=kind;
        }
    }
    Segment *segments = calloc(ns, sizeof(*segments));
    Reloc *relocs = calloc(nr ? nr : 1, sizeof(*relocs));
    names = calloc(import_count ? import_count : 1, sizeof(*names));
    if (!segments || !relocs || !names) fail("allocation failed");
    for (uint64_t i = 0; i < ns; ++i) {
        segments[i].address = read64(f);
        segments[i].size = read64(f);
        segments[i].flags = read64(f);
        if (segments[i].address > size || segments[i].size > size - segments[i].address ||
            segments[i].address % page_size || segments[i].flags > 7) fail("bad segment");
    }
    if (fread(names, 128, import_count, f) != import_count) fail("truncated import names");
    for (uint64_t i = 0; i < import_count; ++i)
        if (!memchr(names[i], 0, 128)) fail("unterminated import name");
    for (uint64_t i = 0; i < nr; ++i) {
        relocs[i].target = read64(f);
        relocs[i].kind = read64(f);
        relocs[i].value = read64(f);
        relocs[i].addend = read64(f);
        if (!mapped(segments, ns, relocs[i].target, 8) || relocs[i].kind > 2 ||
            (relocs[i].kind && relocs[i].value >= import_count) ||
            (relocs[i].kind != 2 && relocs[i].addend) || relocs[i].addend >= page_size) fail("bad relocation");
    }
    for (uint64_t m=0;m<module_count;++m)
        if (!mapped(segments,ns,modules[m].init,1) || (modules[m].tls_module && !mapped(segments,ns,modules[m].tls_address,modules[m].tls_memsz)))
            fail("unmapped module metadata");
    if (module_count && !mapped(segments,ns,procparam,64)) fail("unmapped procparam");
    for (uint64_t i=0;i<import_count;++i) {
        if (!bindings[i]) continue;
        if (!mapped(segments,ns,bindings[i],1)) fail("unmapped native export");
        if (binding_kinds[i]==1) {
            int executable=0;
            for (uint64_t s=0;s<ns;++s)
                if ((segments[s].flags&1) && bindings[i]>=segments[s].address &&
                    bindings[i]-segments[s].address<segments[s].size) executable=1;
            if (!executable) fail("native function is not executable");
        }
    }
    image = allocate(round_page(size));
    if (fread(image, 1, size, f) != size || fgetc(f) != EOF) fail("incorrect memory image size");
    fclose(f);
    if (!cpu_only) {
        char title[128]="PS4 game", serial[16]="UNKNOWN", sfo[4096];
        uint32_t attributes=0;
        snprintf(sfo,sizeof(sfo),"%s/sce_sys/param.sfo",app0 ? app0 : ".");
        sfo_value(sfo,"TITLE",title,sizeof(title),NULL);
        sfo_value(sfo,"TITLE_ID",serial,sizeof(serial),NULL);
        sfo_value(sfo,"ATTRIBUTE",NULL,0,&attributes);
        uint64_t sdk=0;
        if (procparam) memcpy(&sdk,image+procparam+16,8); /* procparam: size, magic, count, sdk_version */
        Gow3GpuConfig gpu={title,serial,user_dir ? user_dir : "user",(uint32_t)sdk,attributes,1920,1080};
        gpu_enabled=1; /* page tracking starts while the rasterizer registers guest memory */
        if (gow3gpu_init(&gpu)) fail("GPU initialization failed");
        printf("GPU: window and Vulkan presenter ready; SDK 0x%08x, %u HLE symbols\n",(unsigned)sdk,gow3gpu_symbol_count());
    }
    unsigned char *traps = allocate(round_page((import_count + 1) * 32));
    unsigned char *data_traps = allocate((import_count + 1) * page_size);
    const char *missing_mode=getenv("GOW3_MISSING_IMPORTS");
    const int go_on=missing_mode && !strcmp(missing_mode,"continue") && !strict_imports;
    if (!go_on) protect(data_traps, (import_count + 1) * page_size, 0); /* else a missing variable reads as zeros */
    /* Guest code ranges: the image itself and the import traps. Done through the boundary so the
     * JIT can translate them (no-op on x86-64 hosts). */
    guest_cpu_code((uintptr_t)image, round_page(size));
    guest_cpu_code((uintptr_t)traps, round_page((import_count + 1) * 32));
    /* The stub below jumps here as guest code: on x86-64 this is the raw function; with the JIT
     * it is the guest-callable thunk for it. */
    const uintptr_t handler = guest_cpu_host_function((void *)unresolved);
    resolved_functions=calloc(import_count ? import_count : 1,sizeof(*resolved_functions));
    for (uint64_t i = 0; i < import_count; ++i) {
        unsigned char *t = traps + i * 32;
        /* SysV: mov edi, index; movabs rax, handler; jmp rax. No fake return values. */
        uint32_t index = (uint32_t)i;
        t[0] = 0x48; t[1] = 0x89; t[2] = 0xfe; /* mov rsi,rdi: preserve arg0 */
        t[3] = 0xbf; memcpy(t + 4, &index, 4);
        t[8] = 0x48; t[9] = 0xb8; memcpy(t + 10, &handler, 8);
        t[18] = 0xff; t[19] = 0xe0;
    }
    for (uint64_t i = 0; i < nr; ++i) {
        uintptr_t value = relocs[i].kind == 2 ? (uintptr_t)(data_traps + page_size * relocs[i].value + relocs[i].addend)
                        : relocs[i].kind == 1 ? (uintptr_t)(traps + 32 * relocs[i].value)
                        : (uintptr_t)image + relocs[i].value;
        if (relocs[i].kind) {
            uintptr_t resolved = runtime_resolve(names[relocs[i].value], relocs[i].kind == 2);
            /* Host functions handed to the guest are wrapped: the guest calls them in its own
             * convention, the boundary converts (a plain cast on x86-64 hosts). */
            if (resolved && relocs[i].kind == 1 && resolved_functions) resolved_functions[relocs[i].value]=resolved;
            if (resolved && relocs[i].kind == 1) value = guest_cpu_host_function((void *)resolved);
            else if (resolved) value = resolved + relocs[i].addend;
            else if (native_libc && bindings[relocs[i].value]) {
                uint64_t address=bindings[relocs[i].value];
                if (binding_kinds[relocs[i].value]!=relocs[i].kind || !mapped(segments,ns,address,relocs[i].addend+1)) fail("native export kind/range mismatch");
                value=(uintptr_t)image+address+relocs[i].addend;
            }
        }
        memcpy(image + relocs[i].target, &value, 8);
    }
    if (go_on) {
        missing_calls=calloc(import_count ? import_count : 1,sizeof(*missing_calls));
        if (!missing_calls) fail("allocation failed");
    }
    if (check_imports || missing_calls) {
        /* Without --cpu-only the GPU library's symbols are registered above. */
        const uint64_t missing=report_missing(relocs,nr,native_libc,bindings);
        fflush(NULL);
        if (check_imports) _exit(missing ? 1 : 0); /* no destructors: GPU threads are running */
    }
    const size_t main_stack=process_parameters(procparam,size);
    if (patch_file) apply_patches(patch_file, segments, ns, relocs, nr);
    for (uint64_t i=0;i<ns;++i)
        if (segments[i].flags & 1) runtime_wwe2k23_install(image, segments[i].address+segments[i].size);
#if defined(GUEST_CPU_NATIVE)
    /* These hooks write x86-64 machine-code stubs straight into the image (0xe9 jumps), which is
     * only meaningful when the game's code runs on the host CPU. Under the JIT the image is
     * translated, so live code patching needs the JIT's own hook path (guest_cpu_hook, not yet
     * wired here): the game runs without cheats, the health bar and the orb multipliers. */
    if (gpu_enabled) install_orb_multiplier(app0, segments, ns, size);
    if (gpu_enabled) install_cheats(app0, segments, ns, size);
    if (gpu_enabled) install_actor_watch(app0, segments, ns, size);
    if (gpu_enabled) install_stat_multipliers(app0, segments, ns, size);
#else
    (void)segments; (void)ns;
#endif
#ifdef _WIN32
    printf("Guest TCB loads redirected to the TEB TLS slot: %" PRIu64 "\n", patch_tcb_loads(segments, ns));
#endif
    protect(traps, round_page((import_count + 1) * 32), 5);
    protect(image, round_page(size), 0);
    int executable_entry = 0;
    for (uint64_t i = 0; i < ns; ++i) {
        protect(image + segments[i].address, round_page(segments[i].size), (unsigned)segments[i].flags);
        if ((segments[i].flags & 1) && entry >= segments[i].address && entry - segments[i].address < segments[i].size)
            executable_entry = 1;
    }
    if (!executable_entry) fail("entry is not executable");
    printf("Mapped %" PRIu64 " bytes, %" PRIu64 " segments; applied %" PRIu64 " relocations\n", size, ns, nr);
    if (native_libc) {
        for (uint64_t m=0;m<module_count;++m) {
            int init_executable=0;
            for (uint64_t i=0;i<ns;++i)
                if ((segments[i].flags&1) && modules[m].init>=segments[i].address && modules[m].init-segments[i].address<segments[i].size) init_executable=1;
            if (!init_executable) fail("module init is not executable");
            if (modules[m].tls_module)
                runtime_set_module_tls(modules[m].tls_module,image+modules[m].tls_address,modules[m].tls_filesz,modules[m].tls_memsz);
        }
        runtime_set_main_tls(image+main_tls[0],main_tls[1],main_tls[2],main_tls[3]);
        runtime_thread_attach_main();
        runtime_set_procparam(image+procparam);
        /* Dependencies start in link order (libc first), as the PS4 dynamic linker does. */
        for (uint64_t m=0;m<module_count;++m) {
            printf("Starting linked module %" PRIu64 " at image offset 0x%" PRIx64 "; native bindings=%" PRIu64 "\n",m,modules[m].init,nb);
            const uint64_t init_args[3]={0,0,0};
            int result=(int)guest_cpu_call((uintptr_t)(image+modules[m].init),3,init_args);
            printf("Module %" PRIu64 " initializer returned %d\n",m,result);
            if (result) fail("module initializer failed");
        }
    }
    printf("Entering original x86-64 code at guest offset 0x%" PRIx64 "\n", entry);
    entered_game=1;
#ifndef _WIN32
    if (gpu_enabled) { pthread_t status; if (!pthread_create(&status,NULL,status_thread,NULL)) pthread_detach(status); }
#endif
    /* Static: the host stack may lie above 47-bit guest addresses (arm64 hosts). */
    static struct { uint64_t argc; const char *argv[2]; } params = {1, {"/app0/eboot.bin", NULL}};
#ifdef _WIN32
    typedef void (ABI *Entry)(void *, void (ABI *)(void));
    (void)main_stack; /* the process has its own */
    ((Entry)(image + entry))(&params, guest_exit);
#else
    /* The guest main thread runs on a stack below 1 TiB like PS4 stacks. */
    unsigned char *stack=runtime_low_map(main_stack,PROT_READ|PROT_WRITE);
    if (!stack) fail("cannot allocate guest main stack");
#if defined(GUEST_CPU_NATIVE)
    enter_on_stack(image+entry,&params,(void *)guest_exit,stack+main_stack-64);
#else
    /* Tell the guest CPU where this thread's guest stack is, then enter the image through the
     * boundary: it converts to the guest's convention and runs the JIT. */
    guest_cpu_thread_stack(stack+main_stack-64,main_stack-64);
    const uint64_t entry_args[2]={(uint64_t)(uintptr_t)&params,guest_cpu_host_function((void *)guest_exit)};
    guest_cpu_call((uintptr_t)(image+entry),2,entry_args);
#endif
#endif
    fail("entry unexpectedly returned");
}
