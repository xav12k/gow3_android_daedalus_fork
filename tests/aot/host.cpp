// Runs the translated program of guest.c on cpu/aot: the image is loaded like src/probe.c does it, with three host functions, the hooks of
// check.py and a signal handler for missing objects.
#include "guest_cpu.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include <sys/mman.h>
#include <unistd.h>

static std::map<std::string, int64_t> places;
static unsigned char* image;
static uint64_t Place(const char* name) { return reinterpret_cast<uintptr_t>(image) + uint64_t(places.at(name)); }
static void* Map(size_t size, int prot) {
    static uintptr_t next = 0x900000000;
    void* p = mmap(reinterpret_cast<void*>(next), size, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    next += (size + 0xffff) & ~size_t(0xffff);
    return p == MAP_FAILED ? nullptr : p;
}
static void Say(int id, int value) { std::printf("say %d %d\n", id, value); std::fflush(stdout); }
static int WithCallback(uintptr_t fn, int n) {
    const uint64_t args[2] = {uint64_t(n), 100};
    return int(guest_cpu_call(fn, 2, args)) + 3;
}
// Plain loads and stores: the memcpy of the test computer may use instructions that phones do not have.
__attribute__((noinline)) static void* Copy(void* to, const void* from, size_t size) {
    for (size_t i = 0; i < size; ++i) static_cast<volatile char*>(to)[i] = static_cast<const volatile char*>(from)[i];
    return to;
}
static int missing;
static void Note(const GuestRegs*, uintptr_t address, int call) { ++missing; std::printf("missing object: %#llx%s\n", (unsigned long long)address, call ? " called" : ""); }
static void Signal(int sig, siginfo_t* info, void* context) {
    if (guest_cpu_handle_fault(sig, info, context) || guest_cpu_handle_null(sig, info, context, Note)) return;
    std::printf("signal %d at %p\n", sig, info->si_addr);
    std::fflush(stdout);
    _exit(3);
}
static void Hooked(GuestRegs* r) { r->gpr[GUEST_RAX] = r->gpr[GUEST_RDI] * 10; r->rip = Place("resume_hooked"); }
static void Returned(GuestRegs* r) {   // the end of the function: pop rbx; ret
    r->gpr[GUEST_RAX] = 77;
    std::memcpy(&r->gpr[GUEST_RBX], reinterpret_cast<void*>(r->gpr[GUEST_RSP]), 8);
    std::memcpy(&r->rip, reinterpret_cast<void*>(r->gpr[GUEST_RSP] + 8), 8);
    r->gpr[GUEST_RSP] += 16;
}
static void Started(GuestRegs* r) {    // push rbp; mov rbp,rsp
    r->gpr[GUEST_RDI] = 50;
    r->gpr[GUEST_RSP] -= 8;
    std::memcpy(reinterpret_cast<void*>(r->gpr[GUEST_RSP]), &r->gpr[GUEST_RBP], 8);
    r->gpr[GUEST_RBP] = r->gpr[GUEST_RSP];
    r->rip = Place("resume_started");
}
static void Continued(GuestRegs* r) { r->gpr[GUEST_RCX] = 123; }
static void Calling(GuestRegs* r) {
    const uint64_t args[2] = {r->gpr[GUEST_RBX], 100};
    r->gpr[GUEST_RAX] = guest_cpu_call(Place("twice"), 2, args);
    r->rip = Place("resume_calling");
}
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    {
        std::ifstream in(argv[2]);
        std::string name; int64_t value;
        while (in >> name >> value) places[name] = value;
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), {});
    size_t at = 8;
    const auto u64 = [&] { uint64_t v; std::memcpy(&v, file.data() + at, 8); at += 8; return v; };
    const uint64_t size = u64(), entry = u64(), segments = u64(), relocs = u64(), imports = u64();
    at += 8 * 6;
    const uint64_t modules = u64();
    at += modules * 56;
    const uint64_t bindings = u64();
    at += bindings * 24 + segments * 24;
    const char* names = file.data() + at;
    at += imports * 128;
    struct Reloc { uint64_t target, kind, value, addend; };
    std::vector<Reloc> list(relocs);
    std::memcpy(list.data(), file.data() + at, relocs * sizeof(Reloc));
    at += relocs * sizeof(Reloc);

    struct sigaction action {};
    action.sa_sigaction = Signal;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    guest_cpu_init(Map);
    if (!guest_cpu_ahead()) return 2;
    image = static_cast<unsigned char*>(Map((size + 0xffff) & ~size_t(0xffff), PROT_READ | PROT_WRITE));
    if (!image) return 2;
    std::memcpy(image, file.data() + at, size);
    guest_cpu_code(reinterpret_cast<uintptr_t>(image), (size + 0xffff) & ~size_t(0xffff));
    void* const functions[] = {reinterpret_cast<void*>(Say), reinterpret_cast<void*>(WithCallback), reinterpret_cast<void*>(Copy)};
    for (const auto& r : list) {
        uint64_t value = reinterpret_cast<uintptr_t>(image) + r.value;
        if (r.kind == 1) {
            const uint64_t index = r.value;
            std::printf("import %llu: %.127s\n", (unsigned long long)index, names + index * 128);
            value = r.target >= uint64_t(places.at("host")) && r.target < uint64_t(places.at("host")) + 24 ?
                        guest_cpu_host_function(functions[(r.target - uint64_t(places.at("host"))) / 8]) : 0;
        } else if (r.kind) {
            continue;
        }
        std::memcpy(image + r.target, &value, 8);
    }
    guest_cpu_allow_null(UINTPTR_MAX, &functions[2], 1);
    const int32_t redirect = int32_t(places.at("patched_to"));
    int set = guest_cpu_patch(Place("patch"), &redirect, 4);
    set += guest_cpu_hook(Place("site_hooked"), 3, Hooked) + guest_cpu_hook(Place("site_returned"), 3, Returned) +
           guest_cpu_hook(Place("started"), 4, Started) + guest_cpu_hook(Place("site_continued"), 6, Continued) +
           guest_cpu_hook(Place("site_calling"), 4, Calling);
    std::printf("%d of 6 changes in the code\n", set);
    static uint64_t block[64];             // the thread's block: fs:[0] is its own address
    block[32] = reinterpret_cast<uintptr_t>(&block[32]);
    guest_cpu_set_gs(&block[32]);
    const uint64_t args[2] = {0, 0};
    guest_cpu_call(reinterpret_cast<uintptr_t>(image) + entry, 2, args);
    std::printf("%d places used missing objects\n", missing);
    guest_cpu_thread_end();
    return set == 6 && missing >= 6 ? 0 : 4;
}
