// the helper for 32-bit games: what the kernel and kaihen need, and the thread. the rest is in ../helper/ops.cpp and code.cpp
#include "../helper/ops.h"
#include "kaihen32.h"
#include <string.h>

extern "C"
{
    __attribute__((visibility("hidden"))) u32  SvcQueryMemory(void* info, u32, u32 address);
    __attribute__((visibility("hidden"))) u32  SvcCreateThread(s32 priority, void (*entry)(void*), void* argument, void* stack_end, s32 core, Handle* out);
    __attribute__((visibility("hidden"))) u32  SvcStartThread(Handle thread);
    __attribute__((visibility("hidden"))) void SvcSleepThread(u32 low, u32 high);
    __attribute__((visibility("hidden"))) u32  SvcSetThreadCoreMask(Handle thread, s32 core, u32 low, u32 high);
    __attribute__((visibility("hidden"))) u32  SvcCloseHandle(Handle handle);
    __attribute__((visibility("hidden"))) u64  SvcGetSystemTick();
    __attribute__((visibility("hidden"))) u32  SvcSendSyncRequest(Handle session);
    __attribute__((visibility("hidden"))) u32  SvcGetInfo(u32 sub_low, u32 id, Handle handle, u32 sub_high, u64* out);
    __attribute__((visibility("hidden"))) u32* GetTls();

    // the game's sdk has the only connection to the service manager
    __attribute__((weak)) Result SmInitialize() __asm__("_ZN2nn2sm10InitializeEv");
    __attribute__((weak)) void   SmFinalize() __asm__("_ZN2nn2sm8FinalizeEv");
    __attribute__((weak)) Result SmGetServiceHandle(Handle* out, const char* name, u32 length) __asm__("_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcj");
}

Result svcQueryMemory(MemoryInfo* info, u32* page, u64 address)
{
    if (address >> 32 != 0)
        return 0xCC01; // like the kernel's for a bad address
    u32 words[16] = {};
    *page = 0;
    const Result rc = SvcQueryMemory(words, 0, (u32)address);
    if (R_FAILED(rc))
        return rc;
    // the address and size can have 32 or 64 bits here. the second word is the upper half of an address, or a size
    if (words[1] == 0)
    {
        memcpy(info, words, sizeof(*info));
        return 0;
    }
    *info = { words[0], words[1], words[2], words[3], words[4], words[5], words[6], 0 };
    return 0;
}

void svcSleepThread(s64 ns) { SvcSleepThread((u32)ns, (u32)((u64)ns >> 32)); }
u64  armGetSystemTick() { return SvcGetSystemTick(); }
u64  armTicksToNs(u64 ticks) { return ticks * 625 / 12; }

// ---- messages. what was in the thread's buffer is put back, the sdk can be in the middle of one

struct Buffer { const void* Data; u32 Size; };

static Result Call(Handle session, u32 command, Handle copied, const Buffer* buffers, u32 buffer_count, const u64* input, u32 count, u64* output)
{
    u32* const tls = GetTls();
    u32 kept[64];
    memcpy(kept, tls, sizeof(kept));
    memset(tls, 0, 0x100);
    u32 at = 0;
    tls[at++] = 4 | buffer_count << 20;
    tls[at++] = (16 + 16 + count * 8) / 4 | 1u << 31;
    tls[at++] = 1 | (copied != 0 ? 1 << 1 : 0); // with the process id
    at += 2;
    if (copied != 0)
        tls[at++] = copied;
    for (u32 i = 0; i < buffer_count; i++)
    {
        tls[at++] = buffers[i].Size;
        tls[at++] = (u32)buffers[i].Data;
        tls[at++] = 0;
    }
    at = (at + 3) & ~3u;
    tls[at] = 0x49434653; // SFCI
    tls[at + 2] = command;
    memcpy(&tls[at + 4], input, count * 8);
    Result rc = SvcSendSyncRequest(session);
    if (R_SUCCEEDED(rc))
    {
        // the answer has no buffers, but can have handles
        u32 start = 2;
        if (tls[1] >> 31 != 0)
            start += 1 + (tls[2] & 1) * 2 + (tls[2] >> 1 & 15) + (tls[2] >> 5 & 15);
        start = (start + 3) & ~3u;
        rc = tls[start] == 0x4F434653 ? tls[start + 2] : 0xFFFF; // SFCO
        if (output != nullptr)
            memcpy(output, &tls[start + 4], 8);
    }
    memcpy(tls, kept, sizeof(kept));
    return rc;
}

Result Kaihen_WriteCode(Service* ro, const CodeWrite* writes, u32 count, const void* data, u32 size)
{
    const Buffer buffers[] = { { writes, count * sizeof(*writes) }, { data, size } };
    const u64 input[] = { 0, count };
    u64 written;
    return Call(ro->session, 65018, 0, buffers, 2, input, 2, &written);
}

static Result OpenRo(Service* out)
{
    // through variables, or the check for null is left out
    Result (*volatile initialize)() = SmInitialize;
    void (*volatile finalize)() = SmFinalize;
    Result (*volatile get)(Handle*, const char*, u32) = SmGetServiceHandle;
    if (initialize == nullptr || finalize == nullptr || get == nullptr)
        return 0x359 | 0x100 << 9;
    Result rc = initialize();
    if (R_FAILED(rc))
        return rc;
    rc = get(&out->session, "ldr:ro", 6);
    finalize();
    if (R_FAILED(rc))
        return rc;
    const u64 input[] = { 0 };
    rc = Call(out->session, 65019, CUR_PROCESS_HANDLE, nullptr, 0, input, 1, nullptr);
    if (R_FAILED(rc))
        SvcCloseHandle(out->session);
    return rc;
}

// ---- the thread

static constexpr s64 IdleNs = 10000000, BusyNs = 300000;
static constexpr u32 BusyLoops = 5000;

__attribute__((section(".data.link"), used, aligned(64))) static TalLink g_Link = { .Magic = TalMagic, .Version = TalVersion, .Bits = 32 };
alignas(16) static u8 g_Stack[0x8000];

static void Run(void*)
{
    u32 busy = 0;
    u64 freeze_at = 0;
    while (true)
    {
        const u32 id = __atomic_load_n(&g_Link.CommandId, __ATOMIC_ACQUIRE);
        if (id != g_Link.DoneId)
        {
            Ops_Run(&g_Link);
            __atomic_store_n(&g_Link.DoneId, id, __ATOMIC_RELEASE);
            busy = BusyLoops;
        }
        const u64 now = armTicksToNs(armGetSystemTick());
        if (now >= freeze_at)
        {
            Ops_Freeze();
            g_Link.Beat++;
            freeze_at = now + IdleNs;
        }
        svcSleepThread(busy != 0 ? BusyNs : IdleNs);
        busy -= busy != 0;
    }
}

// a thread that only gets the time that the game leaves over
static Result Start()
{
    u64 cores = 0, priorities = 0;
    Result rc = SvcGetInfo(0, 0, CUR_PROCESS_HANDLE, 0, &cores);
    if (R_SUCCEEDED(rc))
        rc = SvcGetInfo(0, 1, CUR_PROCESS_HANDLE, 0, &priorities);
    if (R_FAILED(rc))
        return rc;
    cores &= 0xFF;
    if (cores == 0 || priorities == 0)
        return 0x359 | 0x101 << 9;
    const s32 priority = 63 - __builtin_clzll(priorities), core = 63 - __builtin_clzll(cores);
    Handle thread;
    rc = SvcCreateThread(priority, Run, nullptr, g_Stack + sizeof(g_Stack), core, &thread);
    if (R_FAILED(rc))
        return rc;
    SvcSetThreadCoreMask(thread, core, (u32)cores, 0);
    rc = SvcStartThread(thread);
    SvcCloseHandle(thread);
    return rc;
}

// runs before the game's main
extern "C" void HelperInit()
{
    Service ro = {};
    const Result rc = OpenRo(&ro);
    Ops_Init(&g_Link, ro, rc);
    g_Link.ThreadError = Start();
}
