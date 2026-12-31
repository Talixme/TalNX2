// runs the real server, engine, trainer and module with the small game. "console check" only checks the traces
#include "../helper/ops.h"
#include "../engine.h"
#include "../remote.h"
#include "../server.h"
#include "../install.h"
#include "../server.h"
#include "../trainer.h"
#include "nx2-imgui/overlay.h"
#include <kaihen.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <sys/stat.h>

extern "C"
{
    extern u8 game_code[], game_constants[], game_vtable[], game_data[], game_end[], game_update[], game_damage[], game_registers[], game_registers_hook[], game_exclusive[], g_Space[];
    extern u8 _end[];
}
static u64 Main = 0x5100000;
static bool g_IsFlow; // like nx2-flow's game loader: other types of memory, far away, and the module can't write code
static constexpr u64 Loader = 0x5000000, HeapStart = 0x2000000000, HeapSize = 0x2000000;
static MemoryInfo g_Regions[8];
static int g_Count;
static Mutex g_CodeLock;
__attribute__((aligned(0x1000))) static TalLink g_Link = { .Magic = TalMagic, .Version = TalVersion };
const u8 HelperData[0x100] = { 'N', 'S', 'O', '0' };
const size_t HelperSize = sizeof(HelperData);
const u8 Helper32Data[0x100] = "NSO0................................................................";
const size_t Helper32Size = sizeof(Helper32Data);
const u8 FlowHelperData[0x100] = { 'N', 'X', 'H', '1' };
const size_t FlowHelperSize = sizeof(FlowHelperData);
extern const u8 InjectData[4] = {};
extern const size_t InjectSize = 0;
const char AppVersion[] = "1.13.0";

static void AddRegion(u64 start, u64 size, u32 type, u32 perm) { g_Regions[g_Count++] = { start, (size + 0xFFF) & ~0xFFFull, type, 0, perm, 0, 0, 0 }; }

// pages with another permission than the rest of their region
static struct { u64 Page; u32 Perm; } g_Pages[4];
static Mutex g_PageLock;
Result svcSetMemoryPermission(void* address, u64 size, u32 perm)
{
    if (size != 0x1000 || (u64)address % 0x1000 != 0)
        return 2;
    if ((u64)address == 0x2001000000) // like memory that is shared with the graphics chip
        return 0xD401;
    for (auto& page : g_Pages)
        if (page.Page == (u64)address)
            page.Page = 0;
    if (perm != Perm_Rw)
        for (auto& page : g_Pages)
            if (page.Page == 0)
            {
                page = { (u64)address, perm };
                break;
            }
    return mprotect(address, size, perm == Perm_Rw ? PROT_READ | PROT_WRITE : perm == Perm_R ? PROT_READ : PROT_NONE);
}
u8* armGetTls() { alignas(16) static thread_local u8 tls[0x200]; return tls; }

static Result QueryRegion(MemoryInfo* info, u64 address);
Result svcQueryMemory(MemoryInfo* info, u32*, u64 address)
{
    const Result rc = QueryRegion(info, address);
    for (const auto& page : g_Pages)
    {
        const u64 at = page.Page, end = info->addr + info->size;
        if (at == 0 || at < info->addr || at >= end)
            continue;
        if (address >= at && address < at + 0x1000)
            *info = { at, 0x1000, info->type, 0, page.Perm, 0, 0, 0 };
        else if (address < at)
            info->size = at - info->addr;
        else
        {
            info->addr = at + 0x1000;
            info->size = end - info->addr;
        }
    }
    return rc;
}
static Result QueryRegion(MemoryInfo* info, u64 address)
{
    u64 last = 0;
    for (int i = 0; i < g_Count; i++)
    {
        if (address < g_Regions[i].addr)
        {
            *info = { last, g_Regions[i].addr - last, 0, 0, 0, 0, 0, 0 };
            return 0;
        }
        last = g_Regions[i].addr + g_Regions[i].size;
        if (address < last)
        {
            *info = g_Regions[i];
            return 0;
        }
    }
    *info = { last, -last, 0, 0, 0, 0, 0, 0 };
    return 0;
}
Result svcGetInfo(u64* out, u32 id, Handle, u64)
{
    *out = id == InfoType_ProgramId ? 0x0400486024dec000 : id == InfoType_HeapRegionAddress ? HeapStart : id == InfoType_HeapRegionSize ? HeapSize : 0;
    return 0;
}
Result pmdmntGetApplicationProcessId(u64* pid) { *pid = 0x99; return 0; }
static Result WriteCode(const KaihenCodeWrite* writes, size_t count, const void* payload);
Result kaihenWriteCode(Service*, const KaihenCodeWrite* writes, size_t count, const void* payload, size_t, u32*) { return g_IsFlow ? 0x4321 : WriteCode(writes, count, payload); }
static Result WriteCode( const KaihenCodeWrite* writes, size_t count, const void* payload)
{
    const u8* data = (const u8*)payload;
    mutexLock(&g_CodeLock);
    for (size_t i = 0; i < count; i++)
    {
        MemoryInfo info;
        svcQueryMemory(&info, nullptr, writes[i].address);
        if ((info.type != MemType_CodeStatic && info.type != MemType_ModuleCodeStatic) || writes[i].address + writes[i].size > info.addr + info.size || writes[i].size > 0x1000)
        {
            mutexUnlock(&g_CodeLock);
            return 0x1234;
        }
        mprotect((void*)info.addr, info.size, PROT_READ | PROT_WRITE | PROT_EXEC);
        if (writes[i].size == 4)
            __atomic_store_n((u32*)writes[i].address, *(const u32*)data, __ATOMIC_RELEASE);
        else
            memcpy((void*)writes[i].address, data, writes[i].size);
        mprotect((void*)info.addr, info.size, (info.perm & Perm_R) != 0 ? PROT_READ | PROT_EXEC : PROT_EXEC);
        __builtin___clear_cache((char*)writes[i].address, (char*)writes[i].address + writes[i].size);
        data += writes[i].size;
    }
    mutexUnlock(&g_CodeLock);
    return 0;
}
// like the console: not the heap, and only inside of one region
static bool CanReach(u64 address, u64 size)
{
    MemoryInfo info;
    svcQueryMemory(&info, nullptr, address);
    return info.type != 0 && info.type != MemType_Heap && address + size <= info.addr + info.size;
}
Result kaihenQueryApplicationMemory(Service*, Handle, u64 address, MemoryInfo* out) { return svcQueryMemory(out, nullptr, address); }
Result kaihenReadApplicationMemory(Service*, Handle, u64 address, void* out, size_t size)
{
    if (size > 0x400000 || !CanReach(address, size))
        return 1;
    MemoryInfo info;
    svcQueryMemory(&info, nullptr, address);
    const bool is_hidden = info.perm == Perm_X;
    if (is_hidden)
    {
        mutexLock(&g_CodeLock);
        mprotect((void*)info.addr, info.size, PROT_READ | PROT_EXEC);
    }
    memcpy(out, (const void*)address, size);
    if (is_hidden)
    {
        mprotect((void*)info.addr, info.size, PROT_EXEC);
        mutexUnlock(&g_CodeLock);
    }
    return 0;
}
Result kaihenWriteApplicationMemory(Service*, Handle, u64 address, const void* data, size_t size)
{
    if (size > 0x10000 || !CanReach(address, size))
        return 1;
    MemoryInfo info;
    svcQueryMemory(&info, nullptr, address);
    if ((info.perm & Perm_X) != 0)
    {
        for (size_t at = 0; at < size; at += 0x1000)
            if (const KaihenCodeWrite write = { address + at, (u32)(size - at < 0x1000 ? size - at : 0x1000), 0 }; WriteCode(&write, 1, (const u8*)data + at) != 0)
                return 1;
        return 0;
    }
    memcpy((void*)address, data, size);
    __sync_synchronize();
    return 0;
}

void Server_FilesChanged() { puts("files changed"); }
static PadInput g_Pressed;
std::string Remote_TakeScreenshot(u64 offset, void* out, u32 max, u32* size, u64* total) { *total = 0; FILE* f = fopen("screen.jpg", "rb"); if (f) { fseek(f, 0, SEEK_END); *total = ftell(f); fseek(f, offset, SEEK_SET); } *size = f ? fread(out, 1, max, f) : 0; if (f) fclose(f); return *size ? "" : "Can't take a picture of this screen: 0x1"; }
std::string Remote_Press(const PadInput& p) { g_Pressed = p; printf("press %lx %d %d %d\n", p.Buttons, p.LeftX, p.LeftY, p.HoldMs); fflush(stdout); return ""; }
std::string Remote_RemovePad(u64) { return ""; }
std::string Remote_ListPads(std::string* out) { *out = "pads"; return ""; }
std::string Remote_CloseGame(u64) { return ""; }
u32 Remote_ListProcesses(u64* out, u32) { out[0] = 1; out[1] = 0x0400000000000001; return 1; }
std::string Remote_GetName(u64, std::string* name) { *name = "Small Test Game"; return ""; }
bool Overlay_OpenSdCard() { return true; }
void Overlay_Log(const char* format, ...) { va_list a; va_start(a, format); vprintf(format, a); va_end(a); puts(""); }
bool Overlay_ReplaceFile(const char* path, const char*, const void* data, size_t size)
{
    FILE* f = fopen(path, "wb");
    const bool ok = f != nullptr && fwrite(data, 1, size, f) == size;
    if (f != nullptr)
        fclose(f);
    return ok;
}

// what the kernel does with a fault: the process is started again at its first instruction, with the thread's registers in memory
struct Fault { u64 X[9], Lr, Sp, Pc; u32 Flags, Afsr0, Afsr1, Esr; u64 Far; };
static Fault g_Fault;
static u32 g_FaultLock;
static void OnFault(int, siginfo_t* info, void* context)
{
    mcontext_t& m = ((ucontext_t*)context)->uc_mcontext;
    while (__atomic_exchange_n(&g_FaultLock, 1, __ATOMIC_ACQUIRE) != 0)
        usleep(50);
    g_Fault = {};
    memcpy(g_Fault.X, (const void*)m.regs, sizeof(g_Fault.X));
    g_Fault.Lr = m.regs[30];
    g_Fault.Sp = m.sp;
    g_Fault.Pc = m.pc;
    g_Fault.Flags = m.pstate;
    g_Fault.Far = (u64)info->si_addr;
    g_Fault.Esr = 0x24u << 26 | 0xF;
    m.regs[0] = 0x101;
    m.regs[1] = (u64)&g_Fault;
    for (int i = 2; i < 9; i++)
        m.regs[i] = 0xBAD;
    m.pc = Loader;
}
static void OnReturn(int, siginfo_t*, void* context)
{
    mcontext_t& m = ((ucontext_t*)context)->uc_mcontext;
    if (*(const u32*)m.pc != (0xD4200000 | 0x28 << 5))
    {
        printf("the game's own fault handler: at %lx, address %lx\n", g_Fault.Pc, g_Fault.Far);
        _exit(3);
    }
    memcpy((void*)m.regs, g_Fault.X, sizeof(g_Fault.X));
    m.regs[30] = g_Fault.Lr;
    m.sp = g_Fault.Sp;
    m.pc = g_Fault.Pc;
    m.pstate = g_Fault.Flags;
    __atomic_store_n(&g_FaultLock, 0, __ATOMIC_RELEASE);
}

struct Player { u64 Vtable; u8 Unused[0x34]; s32 Health; float Energy; s32 Ammo; u64 Money; };
static_assert(offsetof(Player, Health) == 0x3C && offsetof(Player, Energy) == 0x40 && offsetof(Player, Ammo) == 0x44);

static Player* volatile g_Player;
static u64 In(const u8* symbol) { return Main + (symbol - game_code); }

static void* GameThread(void*)
{
    while (true)
    {
        ((void (*)())In(game_update))();
        if (g_Player->Health <= 0)
            g_Player->Health = 100;
        if (g_Player->Ammo <= 0)
            g_Player->Ammo = 30;
        if (g_Player->Energy > 1000)
            g_Player->Energy = 0;
        usleep(20000);
    }
}
static void* ModuleThread(void*)
{
    while (true)
    {
        const u32 id = __atomic_load_n(&g_Link.CommandId, __ATOMIC_ACQUIRE);
        if (id != g_Link.DoneId)
        {
            Ops_Run(&g_Link);
            __atomic_store_n(&g_Link.DoneId, id, __ATOMIC_RELEASE);
        }
        Watch_Update();
        Ops_Freeze();
        usleep(500);
    }
}
static void* EnemyThread(void* enemy)
{
    while (true)
    {
        ((void (*)(void*, int))In(game_damage))(enemy, 2);
        if (((Player*)enemy)->Health <= 0)
            ((Player*)enemy)->Health = 500;
        usleep(5000);
    }
}
static void* CheckThread(void* bad)
{
    for (int i = 0; i < 3000000; i++)
        if (((u64 (*)())In(game_registers))() != 0)
            __atomic_fetch_add((int*)bad, 1, __ATOMIC_RELAXED);
    return nullptr;
}

static int Check()
{
    int bad = 0;
    u64 rets[8];
    TalTrace trace = {};
    trace.Address = In(game_registers_hook);
    trace.Base = 31;
    trace.Offset = 160;
    trace.Index = 31;
    trace.AccessSize = 8;
    printf("on %u\n", Trace_On(5, trace, rets));
    pthread_t threads[4];
    for (pthread_t& thread : threads)
        pthread_create(&thread, nullptr, CheckThread, &bad);
    // on and off while they run
    for (int i = 0; i < 6; i++)
    {
        usleep(100000);
        const u32 off = Trace_Off(5, rets), on = Trace_On(5, trace, rets);
        if (off != 0 || on != 0)
            bad += 1000000;
    }
    ((u64 (*)())In(game_registers))();
    for (pthread_t& thread : threads)
        pthread_join(thread, nullptr);
    static u8 out[sizeof(TalRecord)];
    Trace_Copy(5, 1, out);
    const TalRecord& r = *(const TalRecord*)out;
    printf("bad %d hits %u matched %u x5 %lx x16 %lx x17 %lx x30 %lx d3 %lx\n", bad, r.Hits, r.Matched, r.X[5], r.X[16], r.X[17], r.X[30], r.D[3]);
    trace.Address = In(game_exclusive) + 4;
    printf("exclusive %u (6)\n", Trace_On(6, trace, rets));
    const bool ok = bad == 0 && r.Hits > 0 && r.X[5] == 0x1005 && r.X[16] == 0x1010 && r.X[17] == 0x1011 && r.X[30] == 0x101E && r.D[3] == 0x0404040404040404;
    puts(ok ? "PASS" : "FAIL");
    return !ok;
}

// each kind of load and store has to do the same with and without a watch
extern "C" { extern u8 game_accesses[], game_accesses_end[]; }
static int CheckAccesses(bool reads)
{
    u8* page = (u8*)HeapStart + 0x700000;
    static u8 results[2][0x1000], registers[2][2][31 * 8 + 32 * 16];
    int bad = 0, count = 0;
    for (u64 at = In(game_accesses); at < In(game_accesses_end); at += 8, count++)
    {
        TalHit hits[TalHitCount];
        u64 rets[8] = {};
        for (int pass = 0; pass < 2; pass++)
        {
            for (int i = 0; i < 0x1000; i++)
                page[i] = i * 7 + (i >> 8);
            static u64 in[31 + 64];
            for (int i = 0; i < 31; i++)
                in[i] = 0x1111111111111111ull * (i % 15 + 1) + i;
            for (int i = 0; i < 64; i++)
                in[31 + i] = 0x0101010101010101ull * (i + 0x80);
            in[1] = (u64)page + 0x400;
            in[2] = 0xFFFFFFFFFFFFFFF0; // -16, also as 32 bits
            in[3] = 8;
            const u64 args[] = { 3, (u64)page + 0x300, 0x200, reads, 0 };
            if (getenv("VERBOSE") && pass == 1)
                printf("%08x\n", *(const u32*)at);
            if (pass == 1 && Watch_On(args, rets) != 0)
                return puts("can't watch"), 1;
            asm volatile(R"(
                stp x29, x30, [sp, #-32]!
                stp x19, x18, [sp, #16]
                str %1, [sp, #-32]!
                str %2, [sp, #16]
                mov x30, %0
                add x29, x30, #248
                ldp q0, q1, [x29]
                ldp q2, q3, [x29, #32]
                ldp q4, q5, [x29, #64]
                ldp x1, x2, [x30, #8]
                ldp x3, x4, [x30, #24]
                ldp x5, x6, [x30, #40]
                ldp x7, x8, [x30, #56]
                ldp x9, x10, [x30, #72]
                ldp x20, x21, [x30, #160]
                ldr x0, [x30]
                ldr x29, [sp]
                blr x29
                str x0, [sp, #8]
                ldr x0, [sp, #16]
                stp x1, x2, [x0, #8]
                stp x3, x4, [x0, #24]
                stp x5, x6, [x0, #40]
                stp x7, x8, [x0, #56]
                stp x9, x10, [x0, #72]
                stp x20, x21, [x0, #160]
                ldr x1, [sp, #8]
                str x1, [x0]
                add x1, x0, #248
                stp q0, q1, [x1]
                stp q2, q3, [x1, #32]
                stp q4, q5, [x1, #64]
                add sp, sp, #32
                ldp x19, x18, [sp, #16]
                ldp x29, x30, [sp], #32
            )" :: "r"(in), "r"(at), "r"(registers[reads][pass]) : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x20", "x21", "q0", "q1", "q2", "q3", "q4", "q5", "memory", "cc");
            if (pass == 1)
            {
                u64 n[8] = {};
                Watch_Copy(3, (u8*)hits, n);
                Watch_Off(3, rets);
                const u32 code = *(const u32*)at;
                const bool is_load = (code >> 22 & 1) != 0 || ((code & 0x3B000000) == 0x39000000 && (code >> 23 & 1) != 0 && (code >> 26 & 1) == 0) || ((code & 0x3B000000) == 0x38000000 && (code >> 23 & 1) != 0 && (code >> 26 & 1) == 0);
                if (n[0] != ((reads || !is_load) ? 1u : 0u) || (n[0] != 0 && hits[0].Pc != at))
                {
                    printf("%08x: %lu hits, reads %d\n", code, n[0], reads);
                    bad++;
                }
            }
            memcpy(results[pass], page, 0x1000);
        }
        if (memcmp(results[0], results[1], 0x1000) != 0 || memcmp(registers[reads][0], registers[reads][1], sizeof(registers[0][0])) != 0)
        {
            printf("%08x is different\n", *(const u32*)at);
            bad++;
        }
    }
    printf("%d kinds of accesses, reads %d, %d wrong\n", count, reads, bad);
    return bad;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    mkdir("sdmc:", 0777);
    mkdir("sdmc:/kaihen", 0777);
    g_IsFlow = argc > 1 && strcmp(argv[1], "flow") == 0;
    if (g_IsFlow)
        Main = 0x30001000;
    const auto map = [](u64 at, u64 size, int prot) { return mmap((void*)at, size, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0); };
    map(Loader, 0x1000, PROT_READ | PROT_EXEC);
    const u64 code = game_constants - game_code, all = game_end - game_code;
    if (g_IsFlow)
        map(Main - 0x1000, 0x1000, PROT_READ | PROT_EXEC);
    if (map(Main, all, PROT_READ | PROT_WRITE | PROT_EXEC) == MAP_FAILED || map(HeapStart, HeapSize, PROT_READ | PROT_WRITE) == MAP_FAILED)
        return 1;
    memcpy((void*)Main, game_code, all);
    __builtin___clear_cache((char*)Main, (char*)Main + code);
    mprotect((void*)Loader, 0x1000, PROT_READ | PROT_WRITE);
    ((u32*)Loader)[0] = 0x14000004;
    ((u32*)Loader)[4] = 0xD4200020; // brk #1
    mprotect((void*)Loader, 0x1000, PROT_READ | PROT_EXEC);
    AddRegion(Loader, 0x1000, MemType_CodeStatic, Perm_Rx);
    struct sigaction action = {};
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    action.sa_sigaction = OnFault;
    sigaction(SIGSEGV, &action, nullptr);
    action.sa_sigaction = OnReturn;
    sigaction(SIGTRAP, &action, nullptr);
    const u32 code_type = g_IsFlow ? MemType_ModuleCodeStatic : MemType_CodeStatic, data_type = g_IsFlow ? MemType_ModuleCodeMutable : MemType_CodeMutable;
    const auto add_game = [&]
    {
        AddRegion(Main - 0x1000 * g_IsFlow, code + 0x1000 * g_IsFlow, code_type, getenv("TAL_XOM") != nullptr ? Perm_X : Perm_Rx); // some games have code that only runs
        if (getenv("TAL_XOM") != nullptr)
            mprotect((void*)(Main - 0x1000 * g_IsFlow), code + 0x1000 * g_IsFlow, PROT_EXEC);
        AddRegion(In(game_constants), game_data - game_constants, code_type, Perm_R);
        AddRegion(In(game_data), 0x1000, data_type, Perm_Rw);
    };
    if (!g_IsFlow)
        add_game();
    AddRegion((u64)g_Space & ~0xFFFull, 0x11000, code_type, Perm_Rx);
    // the link is at the start of the data
    AddRegion((u64)&g_Link, (u64)_end - (u64)&g_Link, data_type, Perm_Rw);
    if (g_IsFlow)
        add_game();
    AddRegion(HeapStart, HeapSize, MemType_Heap, Perm_Rw);

    // global -> manager + 0x18 -> player
    u64* manager = (u64*)(HeapStart + 0x123450);
    Player* player = (Player*)(HeapStart + 0x456780), *enemy = (Player*)(HeapStart + 0x9ABC00);
    *(u64*)(In(game_data) + 0x100) = (u64)manager;
    manager[3] = (u64)player;
    *player = { In(game_vtable), {}, 100, 7.25f, 30, 12345 };
    *enemy = { In(game_vtable), {}, 500, 1, 1, 0 };
    g_Player = player;
    if (g_IsFlow)
    {
        g_Link.Main = Main;
        g_Link.Title = 0x0400f2c0115b6000;
        mkdir("sdmc:/nx2-flow", 0777);
        // another game that was started before, and the one that runs
        for (const auto& [name, main] : { std::pair("0400000000001000", 0x7000000ul), std::pair("0400f2c0115b6000", Main) })
        {
            const std::string folder = std::string("sdmc:/nx2-flow/") + name;
            mkdir(folder.c_str(), 0777);
            FILE* f = fopen((folder + "/log.txt").c_str(), "wb");
            fprintf(f, "[game] display version from NUP: \"1.4.2\"\n[load] main: whole, at 0x%lx (its image at 0x1): code 1000 bytes\n", main);
            fclose(f);
        }
    }
    Ops_Init(&g_Link, {}, 0);
    pthread_t thread;
    if (argc > 1 && !g_IsFlow)
        return Check() + CheckAccesses(false) + CheckAccesses(true) != 0;
    // stacks are memory that the game can see
    pthread_attr_t game;
    pthread_attr_init(&game);
    pthread_attr_setstack(&game, (void*)(HeapStart + 0x1800000), 0x40000);
    pthread_create(&thread, &game, GameThread, nullptr);
    pthread_create(&thread, nullptr, EnemyThread, enemy);
    // like the module's own, in its data, where the plugin can read what is on it
    alignas(0x1000) static u8 stack[0x40000];
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstack(&attributes, stack, sizeof(stack));
    pthread_create(&thread, &attributes, ModuleThread, nullptr);
    Server_Start();
    puts("ready");
    // the same as main.cpp's TurnOffCheats
    static bool stops;
    signal(SIGUSR1, [](int) { stops = true; });
    while (true)
    {
        if (__atomic_exchange_n(&stops, false, __ATOMIC_ACQ_REL))
        {
            Trainer_Unload();
            while (Trainer_Update()) {}
            Command clear = { .Op = TalOp_Clear };
            Engine_Run(clear);
            puts("stopped");
        }
        if (!Trainer_Update())
            usleep(20000);
    }
}
