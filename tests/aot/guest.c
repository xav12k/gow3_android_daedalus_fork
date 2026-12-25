/* A made-up program for the PS4 (x86-64), for tests/aot/check.py: it uses what the fixes of WWE 2K23 need from translated code. Linked
 * by guest.ld to fixed places, with a table of host functions at 0x1c00. */
typedef struct Obj { int a; struct Obj *next; float f[8]; int (*fn)(int); } Obj;
typedef float V8 __attribute__((vector_size(32),aligned(4)));
#pragma GCC visibility push(hidden)
extern void *const host[];
#define say ((void (*)(int,int))host[0])
#define with_callback ((int (*)(int (*)(int,int),int))host[1])
#define copy ((void *(*)(void *,const void *,unsigned long))host[2])
#define KEEP __attribute__((noinline))
extern int hooked(int), returned(int), started(int), patched(void), continued(int), calling(int);
int number_a, number_b, stored;
KEEP static int sum(int n) { int s=0; for (int i=1;i<=n;++i) s+=i*i; return s; }
KEEP static float mean(const Obj *o) { V8 v=*(const V8 *)o->f; float s=0; for (int i=0;i<8;++i) s+=v[i]; return s+1; }
KEEP static void store(Obj *o) { o->a=5; *(V8 *)o->f=(V8){1,2,3,4,5,6,7,8}; __atomic_fetch_add(&o->a,1,__ATOMIC_SEQ_CST); }
KEEP static int call(Obj *o, int n) { return o->fn(n)+1; }
KEEP static int jump(Obj *o, int n) { return o->fn(n); }
KEEP static int choose(int n) {
    switch (n) { case 0: return 7; case 1: return sum(3); case 2: return -4; case 3: stored=9; return 11; case 4: return stored; case 5: return 1; case 6: return sum(2); default: return 100; }
}
KEEP int twice(int n, int more) { return n*2+more; }
void start(Obj *none, int n) {
    int memory[4]={1,2,3,4};
    say(1,sum(10));
    say(2,none->a); say(3,none->next->a); say(4,(int)mean(none)); store(none);
    say(5,call(none,5)); say(6,jump(none,5));
    for (int i=0;i<8;++i) say(10+i,choose(i+n));
    copy(memory,none,8); say(20,memory[0]+memory[1]+memory[2]+memory[3]);
    say(30,hooked(3)); say(31,returned(4)); say(32,started(5)); say(33,continued(6)); say(34,calling(7));
    number_a=1000; number_b=2000;
    say(35,patched());
    say(36,with_callback(twice,20));
    static int counter; for (int i=0;i<5;++i) __atomic_fetch_add(&counter,3,__ATOMIC_SEQ_CST); say(37,counter);
    float x=2.0f; for (int i=0;i<3;++i) x=__builtin_sqrtf(x*x*x+1); say(38,(int)(x*1000));
}
__asm__(
"    .globl hooked\n    .type hooked,@function\nhooked:\n    .cfi_startproc\n    push %rbp\n    .cfi_def_cfa_offset 16\n    mov %rsp,%rbp\n    mov %edi,%eax\n"
"    .globl site_hooked\nsite_hooked:\n    imul $3,%eax,%eax\n    .globl resume_hooked\nresume_hooked:\n    add $1,%eax\n    pop %rbp\n    ret\n    .cfi_endproc\n    .size hooked,.-hooked\n"
"    .globl returned\n    .type returned,@function\nreturned:\n    .cfi_startproc\n    push %rbx\n    .cfi_def_cfa_offset 16\n    mov %edi,%ebx\n"
"    .globl site_returned\nsite_returned:\n    lea 1(%rbx),%eax\n    pop %rbx\n    ret\n    .cfi_endproc\n    .size returned,.-returned\n"
"    .globl started\n    .type started,@function\nstarted:\n    .cfi_startproc\n    push %rbp\n    .cfi_def_cfa_offset 16\n    mov %rsp,%rbp\n    .globl resume_started\nresume_started:\n    lea 5(%rdi),%eax\n    pop %rbp\n    ret\n    .cfi_endproc\n    .size started,.-started\n"
"    .globl patched\n    .type patched,@function\npatched:\n    .cfi_startproc\n    .globl site_patched\nsite_patched:\n    mov number_a(%rip),%eax\n    add $1,%eax\n    ret\n    .cfi_endproc\n    .size patched,.-patched\n"
"    .globl continued\n    .type continued,@function\ncontinued:\n    .cfi_startproc\n    mov %edi,%ecx\n    xor %eax,%eax\n"
"    .globl site_continued\nsite_continued:\n    mov %ecx,number_b(%rip)\n    mov number_b(%rip),%eax\n    ret\n    .cfi_endproc\n    .size continued,.-continued\n"
"    .globl calling\n    .type calling,@function\ncalling:\n    .cfi_startproc\n    push %rbx\n    .cfi_def_cfa_offset 16\n    mov %edi,%ebx\n    lea twice(%rip),%rax\n"
"    .globl site_calling\nsite_calling:\n    mov %ebx,%edi\n    call *%rax\n    .globl resume_calling\nresume_calling:\n    add %ebx,%eax\n    pop %rbx\n    ret\n    .cfi_endproc\n    .size calling,.-calling\n"
);
