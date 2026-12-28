// runs the start code that the plugin puts into a game. its system calls are emulated here
#include "../engine.h"
#include "../inject.h"
#include "../install.h"
#include "nx2-imgui/overlay.h"
#include <assert.h>
#include <kaihen.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>

static constexpr u64 LoaderCode = 0x7000000000, LoaderData = 0x7000002000, MainCode = 0x40000000, MainData = 0x40004000, Heap = 0x2000000000;
static constexpr u32 GoodHandle = 0x5501E8, SleepSvc = 0xD4000161;
static u64 g_HeapSize = 0x400000, g_Target, g_Source, g_TargetSize;
static MemoryInfo g_Regions[16];
static int g_Count, g_Sends, g_Starts, g_Mode; // 1: no memory, 2: no mapping, 3: the module fails, 4: the thread is gone, 6: a very large game, 7: in a title that has modules too, 8: that title without nx2-flow
static u64 g_SleepNs;
__attribute__((section(".data"))) extern const u8 FlowHelperData[0x3000 + 80 + 8] = {};
extern const size_t FlowHelperSize = sizeof(FlowHelperData);
extern const u8 HelperData[] = { 0 };
extern const size_t HelperSize = 1;
extern const u8 InjectData[] = {
#include "/tmp/tal/inject_bin.h"
};
extern const size_t InjectSize = sizeof(InjectData);
void Overlay_Log(const char*, ...) {}

static void Add(u64 start, u64 size, u32 type, u32 perm)
{
    int i = g_Count++;
    for (; i > 0 && g_Regions[i - 1].addr > start; i--)
        g_Regions[i] = g_Regions[i - 1];
    g_Regions[i] = { start, size, type, 0, perm, 0, 0, 0 };
}
Result svcQueryMemory(MemoryInfo* info, u32*, u64 address)
{
    u64 last = 0;
    for (int i = 0; i < g_Count; i++)
    {
        MemoryInfo r = g_Regions[i];
        if (r.addr == Heap) r.size = g_HeapSize;
        if (address < r.addr) { *info = { last, r.addr - last, 0, 0, 0, 0, 0, 0 }; return 0; }
        last = r.addr + r.size;
        if (address < last) { *info = r; return 0; }
    }
    *info = { last, -last, 0, 0, 0, 0, 0, 0 };
    return 0;
}
Result svcGetInfo(u64* out, u32 id, Handle, u64) { *out = id == InfoType_HeapRegionAddress ? Heap : id == InfoType_HeapRegionSize ? 0x1000000000 : 0; return 0; }
Result pmdmntGetApplicationProcessId(u64* pid) { *pid = 0x99; return 0; }
Result kaihenQueryApplicationMemory(Service*, Handle, u64 address, MemoryInfo* out) { return svcQueryMemory(out, nullptr, address); }
static MemoryInfo* Reach(u64 address, u64 size)
{
    static MemoryInfo info;
    svcQueryMemory(&info, nullptr, address);
    return info.type != 0 && info.type != MemType_Heap && address + size <= info.addr + info.size ? &info : nullptr;
}
static bool IsTarget(u64 a) { return g_Target != 0 && a - g_Target < g_TargetSize; }
Result kaihenReadApplicationMemory(Service*, Handle, u64 address, void* out, size_t size)
{
    if (size > 0x400000 || !Reach(address, size)) return 1;
    memcpy(out, (void*)address, size);
    if (address < 0x7000001000 && address >= LoaderCode) // show the system calls again
        for (size_t i = 0; i + 4 <= size; i += 4)
            if (u32& w = *(u32*)((u8*)out + i); (w & 0xFFE0001F) == 0xD4200000) w = 0xD4000001 | (w & 0x1FFFE0);
    return 0;
}
Result kaihenWriteApplicationMemory(Service*, Handle, u64 address, const void* data, size_t size)
{
    const MemoryInfo* info = Reach(address, size);
    if (size > 0x10000 || info == nullptr) return 1;
    const bool is_code = (info->perm & Perm_X) != 0;
    memcpy((void*)address, data, size);
    if (is_code && !IsTarget(address))
        for (u32* w = (u32*)address; (u64)(w + 1) <= address + size; w++)
            if ((*w & 0xFFE0001F) == 0xD4000001)
                __atomic_store_n(w, 0xD4200000 | (*w & 0x1FFFE0), __ATOMIC_RELEASE);
            else if ((*w & 0xFFFFFFE0) == 0xD53BD060)
                *w = 0xD4200000 | (0x900 + (*w & 31)) << 5;
    __builtin___clear_cache((char*)address, (char*)address + size);
    return 0;
}

static thread_local u8 g_Tls[0x200] __attribute__((aligned(16)));
static u64 g_StackLow = ~0ull;
extern "C" int StartModule(const void* api)
{
    assert(api == nullptr);
    TalLink* link = (TalLink*)(g_Target + 0x3000);
    assert(link->Main == MainCode && link->Title == 0x0400123400000000);
    assert(*(u64*)(g_Target + 0x3000 + 0xE00) == g_Target + 0x1000); // the relocation
    assert(*(u64*)(g_Target + 0x4000) == 0);
    g_Starts++;
    if (g_Mode == 3) return 0x1234;
    link->Input = 1;
    return 0;
}
static u32 Send(u32 handle)
{
    g_Sends++;
    const u32* w = (const u32*)g_Tls;
    assert((w[0] & 0xFFFF) == 4 && ((w[0] >> 20) & 15) == 1); // a request with one buffer to send
    assert(w[1] >> 31 == 1 && (w[2] & 1) == 1);               // with the pid
    const u32* buffer = w + 5;
    const u64 size = buffer[0], from = buffer[1] | (u64)((buffer[2] >> 28) & 15) << 32 | (u64)((buffer[2] >> 2) & 0x3FFFFF) << 36;
    const u32* in = (const u32*)(((u64)(w + 8) + 15) & ~15ull);
    assert(in[0] == 0x49434653 && in[2] == 65017);
    u64 args[5]; memcpy(args, in + 4, sizeof(args));
    const KaihenJitImageRange* ranges = (const KaihenJitImageRange*)from;
    assert(size == 3 * sizeof(*ranges) && args[4] == 3 && args[0] == 0);
    memset(g_Tls, 0, sizeof(g_Tls));
    u32* out = (u32*)(((u64)(g_Tls + 8) + 15) & ~15ull);
    ((u32*)g_Tls)[1] = 8;
    out[0] = 0x4F434653;
    out[2] = handle != GoodHandle ? 0xF601 : g_Mode == 2 ? 0xD401 : 0;
    if (out[2] != 0) return 0;
    assert(args[2] % 0x1000 == 0 && args[2] + args[3] <= Heap + g_HeapSize && args[1] % 0x1000 == 0);
    g_Target = args[1]; g_Source = args[2]; g_TargetSize = args[3];
    MemoryInfo info; svcQueryMemory(&info, nullptr, g_Target);
    assert(info.type == 0 && g_Target + g_TargetSize <= info.addr + info.size);
    printf("target %lx size %lx\n", g_Target, g_TargetSize); fflush(stdout);
    assert(mmap((void*)g_Target, g_TargetSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)g_Target);
    assert(ranges[0].offset == 0x1000 && ranges[0].permission == Perm_Rx && ranges[1].permission == Perm_R && ranges[2].permission == Perm_Rw);
    u64 at = 0x1000;
    Add(g_Target, 0x1000, MemType_CodeStatic, Perm_R);
    for (int i = 0; i < 3; i++) { assert(ranges[i].offset == at); at += ranges[i].size; Add(g_Target + ranges[i].offset, ranges[i].size, i == 2 ? MemType_CodeMutable : MemType_CodeStatic, ranges[i].permission); }
    assert(at == g_TargetSize);
    return 0;
}
static void OnTrap(int, siginfo_t*, void* context)
{
    mcontext_t& m = ((ucontext_t*)context)->uc_mcontext;
    const u32 id = (*(const u32*)m.pc >> 5) & 0xFFFF;
    auto x = m.regs;
    if (m.sp < g_StackLow) g_StackLow = m.sp;
    m.pc += 4;
    if (id >= 0x900 && id < 0x91F) { x[id - 0x900] = (u64)g_Tls; return; }
    MemoryInfo info;
    switch (id)
    {
    case 0x1: if (g_Mode == 1) { x[0] = 0xD001; break; } assert(x[1] % 0x200000 == 0 && x[1] > g_HeapSize); g_HeapSize = x[1]; x[0] = 0; x[1] = Heap; break;
    case 0x6: { MemoryInfo* out = (MemoryInfo*)x[0]; svcQueryMemory(&info, nullptr, x[2]); *out = info; x[0] = 0; x[1] = 0; break; }
    case 0x29: { u64 v; svcGetInfo(&v, x[1], 0, 0); x[0] = 0; x[1] = v; break; }
    case 0x21: x[0] = Send(x[0]); break;
    case 0xB: g_SleepNs += x[0]; usleep(3000); break;
    default: printf("svc %x\n", id); abort();
    }
    for (int i = 2; i < 18; i++) x[i] = 0xBAD0000 + i; // like the kernel, or worse
}
static volatile bool g_Ends;
static void* Sampler(void*)
{
    while (!g_Ends)
    {
        u64 x19 = 0x1919;
        // the thread's own registers must stay
        asm volatile("mov x0, #1234\nmov x20, %1\nmov x21, #0x15\nblr %0\ncmp x20, %1\nccmp x21, #0x15, #0, eq\nb.eq 1f\nbrk #0xFFF\n1:" :: "r"(LoaderCode + 0x100), "r"(x19)
            : "x0","x1","x2","x3","x4","x5","x6","x7","x8","x9","x10","x11","x12","x13","x14","x15","x16","x17","x20","x21","x30","cc","memory");
    }
    return nullptr;
}
int main(int argc, char** argv)
{
    g_Mode = argc > 1 ? atoi(argv[1]) : 0;
    struct sigaction a = {}; a.sa_sigaction = OnTrap; a.sa_flags = SA_SIGINFO | SA_NODEFER; sigaction(SIGTRAP, &a, nullptr);
    for (const u64 at : { LoaderCode, MainCode })
        assert(mmap((void*)at, 0x8000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)at);
    memset((void*)LoaderCode, 0x11, 0x1000 - 100);
    memset((void*)MainCode, 0x22, 0x4000 - 2976);
    Add(LoaderCode, 0x1000, MemType_CodeStatic, Perm_Rx); Add(LoaderData, 0x3000, MemType_CodeMutable, Perm_Rw);
    Add(MainCode, 0x4000, MemType_ModuleCodeStatic, Perm_Rx); Add(MainData, 0x4000, MemType_ModuleCodeMutable, Perm_Rw); Add(Heap, 1, MemType_Heap, Perm_Rw);
    if (g_Mode == 6) Add(MainData + 0x4000, 0x10000000, MemType_Reserved + 0x20, Perm_Rw); // so that free memory is far away
    if (g_Mode >= 7)
    {
        const u64 host = 0x6000000000, size = g_Mode == 7 ? 0x10000 : 0x3000;
        assert(mmap((void*)host, 0x20000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)host);
        Add(host, size, MemType_CodeStatic, Perm_Rx); Add(host + 0x18000, 0x4000, MemType_CodeStatic, Perm_Rx); Add(host + 0x1C000, 0x1000, MemType_CodeMutable, Perm_Rw);
        const GameInfo info = Engine_GetInfo();
        printf("flow %d, %zu modules, build \"%s\"\n", info.IsFromFlow, info.Modules.size(), info.BuildId.c_str());
        assert(info.IsFromFlow == (g_Mode == 7) && info.Modules.size() == (g_Mode == 7 ? 1 : 3) && info.BuildId.empty() == (g_Mode == 7));
        if (g_Mode == 8) return puts("ok"), 0;
    }
    const u32 sleep[] = { 0xD4200000 | 0xB << 5, 0xD65F03C0 };
    memcpy((void*)(LoaderCode + 0x100), sleep, 8);
    static u8 before[0x9000]; memcpy(before, (void*)LoaderCode, 0x1000); memcpy(before + 0x1000, (void*)MainCode, 0x4000);
    // the header that says where the module's data ends
    ((u32*)MainCode)[1] = 0x200; const u32 mod[] = { 0x30444F4D, 0, 0, (u32)(MainData + 0x3456 - MainCode - 0x200) }; memcpy((void*)(MainCode + 0x200), mod, 16);
    memcpy(before + 0x1000, (void*)MainCode, 0x4000);
    u64* const state = (u64*)(MainData + 0x3460);
    u64* names = (u64*)(LoaderData + 0x1008); names[0] = 0x6F723A72646C; names[1] = 0x123456; // another service
    names = (u64*)(MainData + 0x808); const u64 name = 0x6F723A72646C; ((u32*)names)[0] = GoodHandle; memcpy((u32*)names + 1, &name, 8);
    // an older module that doesn't fit
    TalLink* old = (TalLink*)(LoaderData + 0); if (g_Mode == 5) { old->Magic = TalMagic; old->Version = 2; }
    // a module: code, constants, data with the link, and bss
    u8* f = const_cast<u8*>(FlowHelperData); 
    u32 header[] = { 0x3148584E, 1, 0, 0, 0,0,0,0,0,0,0,0, 80 + 0x3000 + 8, 0x3000, 0x2000, 0x3000, 0x2000, 0x1000, 1, 0 }; static_assert(sizeof(header) == 80);
    memcpy(f, header, 80);
    const u32 entry[] = { 0x58000050, 0xD61F0200 }; const u64 to = (u64)StartModule;
    memcpy(f + 80, entry, 8); memcpy(f + 88, &to, 8);
    TalLink link = { .Magic = TalMagic, .Version = TalVersion }; memcpy(f + 80 + 0x2000, &link, sizeof(link));
    const u32 reloc[] = { 0x3E00, 0x1000 }; memcpy(f + 80 + 0x3000, reloc, 8);
    pthread_t thread; for (int i = 0; g_Mode != 4 && i < 4; i++) pthread_create(&thread, nullptr, Sampler, nullptr);
    printf("before: %s\n", GetErrorText(Engine_GetInfo().Error));
    const std::string error = Engine_Inject(MainCode, 0x0400123400000000);
    const GameInfo info = Engine_GetInfo();
    printf("mode %d: '%s', then %s, title %lx, sends %d, starts %d, stack %ld\n", g_Mode, error.c_str(), GetErrorText(info.Error), info.ProgramId, g_Sends, g_Starts, 0l);
    usleep(20000);
    // only the start code is left, and the threads still sleep
    assert(memcmp(before, (void*)LoaderCode, 0x1000 - 100) == 0 && memcmp(before + 0x1000, (void*)MainCode, 0x4000 - 2976) == 0);
    assert(state[0] == 0 && state[1] == 0 && g_Starts <= 1);
    const u64 slept = g_SleepNs; usleep(50000); assert(g_Mode == 4 || g_SleepNs > slept);
    const bool should_work = g_Mode == 0 || g_Mode == 5 || g_Mode == 6 || g_Mode == 7;
    if (g_Mode == 6) assert(g_Target > MainCode + 0x10000000);
    assert(error.empty() == should_work && (info.Error == 0) == should_work);
    puts("ok");
}
