// kaihen loads this into the game, next to its code. a plugin can't reach the game's heap from outside
#include "../../../src/common/thread.h"
#include "ops.h"
#include <kaihen.h>

static constexpr s64 IdleNs = 10000000, BusyNs = 300000;
static constexpr u32 BusyLoops = 5000; // about 1.5 seconds after the last command

extern "C"
{
    // the game's loader wants room for its own data about this file
    __attribute__((aligned(16))) u8 g_ModuleObject[0x400];
    void HelperInit();

#ifndef TAL_NXH
    // the game's sdk has the only connection to the service manager. noplt, or the check for null doesn't work
    __attribute__((weak, noplt)) Result SmInitialize() __asm__("_ZN2nn2sm10InitializeEv");
    __attribute__((weak, noplt)) void   SmFinalize() __asm__("_ZN2nn2sm8FinalizeEv");
    __attribute__((weak, noplt)) Result SmGetServiceHandle(Handle* out, const char* name, size_t length) __asm__("_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcm");
#endif
}

__attribute__((section(".data.link"), used, aligned(64))) static TalLink g_Link = { .Magic = TalMagic, .Version = TalVersion };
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
        Watch_Update();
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

#ifdef TAL_NXH
// what nx2-flow's game loader gives a file like this, from its nx2_hook.h
struct NxhApi
{
    u32 Size, Version;
    void (*Log)(const char* format, ...);
    void* (*At)(const char* module, u64 offset);
    int (*Swap)(const char* module, u64 slot, u64 expect, u32 first, void* mine);
    int (*On)(const char* name);
    u64 (*Title)();
    const char* (*VersionOfGame)();
};

// runs before the game does. 0 if it worked
extern "C" int NxhStart(const NxhApi* api)
{
    if (api == nullptr)
    {
        // the plugin put it into a game that already runs, and wrote what the api says into the link
        Ops_Init(&g_Link, {}, 0);
        g_Link.ThreadError = StartIdleThread(Run, g_Stack + sizeof(g_Stack));
        return g_Link.ThreadError;
    }
    if (api->Version != 1 || api->Size < sizeof(NxhApi))
        return 1;
    g_Link.Main = (u64)api->At("main", 0);
    g_Link.Title = api->Title();
    Ops_Init(&g_Link, {}, 0);
    g_Link.ThreadError = StartIdleThread(Run, g_Stack + sizeof(g_Stack));
    api->Log("[talnx2] %s\n", R_SUCCEEDED(g_Link.ThreadError) ? "started" : "can't start its thread");
    return 0;
}
#else
static Result OpenRo(Service* out)
{
    if (SmInitialize == nullptr || SmFinalize == nullptr || SmGetServiceHandle == nullptr)
        return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    Result rc = SmInitialize();
    if (R_FAILED(rc))
        return rc;
    static constexpr char name[] = "ldr:ro";
    Handle session;
    rc = SmGetServiceHandle(&session, name, sizeof(name) - 1);
    SmFinalize();
    if (R_FAILED(rc))
        return rc;
    serviceCreate(out, session);
    rc = kaihenAttachProcess(out);
    if (R_FAILED(rc))
        serviceClose(out);
    return rc;
}

// runs before the game's main. other threads can't use the sdk's functions
void HelperInit()
{
    Service ro = {};
    const Result rc = OpenRo(&ro);
    Ops_Init(&g_Link, ro, rc);
    g_Link.ThreadError = StartIdleThread(Run, g_Stack + sizeof(g_Stack));
}
#endif
