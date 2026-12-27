// finds what uses an address, and stops threads. there are no watchpoints for programs without a debugger, so this takes the
// permission to write to the page away. each write then comes here, is noted, done for the thread, and the thread goes on
#include "ops.h"
#include <string.h>

static constexpr u64 PageSize = 0x1000;
static constexpr u64 AloneNs = 10000000000; // without the pc for this long, stopped threads go on

extern "C"
{
    __attribute__((visibility("hidden"))) void Debug_Enter();
    __attribute__((visibility("hidden"))) u64 g_DebugOriginal; // where the first instruction of the process went to
}
asm(R"(
    .pushsection .bss.g_DebugStack, "aw", %nobits
    .balign 16
    .zero 0x8000
    .global g_DebugStackEnd
    .hidden g_DebugStackEnd
g_DebugStackEnd:
    .zero 16
    .popsection
)");

// what the kernel leaves
struct KernelFrame
{
    u64 X[9], Lr, Sp, Pc;
    u32 Flags, Afsr0, Afsr1, Esr;
    u64 Far;
};

// what Debug_Enter saved
struct SavedFrame
{
    u64 Kind;
    KernelFrame* Kernel;
    u64 Sp, X9[21], X30, Reserved; // x9 to x29
    u64 Q[32][2];
};
static_assert(sizeof(SavedFrame) == 720);

struct Watch
{
    u32  IsOn;
    bool Reads, Stops;
    u64  Start, End, Page;
    u32  HitCount;
    TalHit Hits[TalHitCount];
};

static Watch   g_Watches[TalWatchCount];
static u32     g_Lock;
static bool    g_IsOpen[TalWatchCount]; // the page can be written until the next update
static bool    g_HasEntry;
static TalStop g_Stop;
static u32     g_StopOwner, g_StopNumber;
static bool    g_HasRegisters;
static u64     g_LastPoll;
static u64     g_First, g_FirstUntil; // the thread that makes a step, others wait for it

static u64 Now() { return armTicksToNs(armGetSystemTick()); }

static void Lock()
{
    while (__atomic_exchange_n(&g_Lock, 1, __ATOMIC_ACQUIRE) != 0)
        svcSleepThread(20000);
}
static void Unlock() { __atomic_store_n(&g_Lock, 0, __ATOMIC_RELEASE); }

// ---- stopping

// from x29, where functions keep the one of their caller and where they return to
static void FindCalls(TalStop* stop)
{
    u64 frame = stop->X[29];
    MemoryInfo info;
    for (int i = 0; i < TalCallCount && frame % 16 == 0 && frame >= stop->Sp && FindMemory(frame, 16, &info); i++)
    {
        const u64* values = (const u64*)frame;
        stop->Calls[i] = values[1];
        if (values[0] <= frame)
            break;
        frame = values[0];
    }
}

bool Stop_Wait(TalStop* stop, const u32* is_on)
{
    // the kernel ends the game if such a thread waits
    if (*(const volatile u16*)((const u8*)armGetTls() + 0x100) != 0)
        return false;
    // others wait until it's their turn
    const u64 self = (u64)armGetTls();
    const auto must_wait = [&]
    {
        const u64 first = __atomic_load_n(&g_First, __ATOMIC_ACQUIRE);
        return first != 0 && first != self && Now() < g_FirstUntil;
    };
    while (must_wait() || __atomic_exchange_n(&g_StopOwner, 1, __ATOMIC_ACQUIRE) != 0)
        svcSleepThread(2000000);
    __atomic_store_n(&g_First, 0, __ATOMIC_RELEASE);
    bool has_registers = false;
    if (__atomic_load_n(is_on, __ATOMIC_ACQUIRE) != 0 && Now() < __atomic_load_n(&g_LastPoll, __ATOMIC_RELAXED) + AloneNs)
    {
        stop->Thread = (u64)armGetTls();
        stop->Number = ++g_StopNumber;
        FindCalls(stop);
        memcpy(&g_Stop, stop, sizeof(g_Stop));
        g_HasRegisters = false;
        __atomic_store_n(&g_Stop.State, (u32)TalStop_Stopped, __ATOMIC_RELEASE);
        while (__atomic_load_n(&g_Stop.State, __ATOMIC_ACQUIRE) == TalStop_Stopped)
            svcSleepThread(1000000);
        has_registers = g_HasRegisters;
        if (has_registers)
            memcpy(stop, &g_Stop, sizeof(g_Stop));
        __atomic_store_n(&g_Stop.State, (u32)TalStop_None, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_StopOwner, 0, __ATOMIC_RELEASE);
    return has_registers;
}

void Stop_Copy(TalStop* out)
{
    __atomic_store_n(&g_LastPoll, Now(), __ATOMIC_RELAXED);
    memcpy(out, &g_Stop, sizeof(g_Stop));
}

u32 Stop_Resume(const TalStop* registers, u64 thread)
{
    if (__atomic_load_n(&g_Stop.State, __ATOMIC_ACQUIRE) != TalStop_Stopped)
        return TalError_NotOn;
    if (registers != nullptr)
    {
        memcpy(g_Stop.X, registers->X, sizeof(g_Stop.X));
        memcpy(g_Stop.Q, registers->Q, sizeof(g_Stop.Q));
        g_Stop.Flags = registers->Flags;
        g_HasRegisters = true;
    }
    g_FirstUntil = Now() + 2000000000;
    __atomic_store_n(&g_First, thread, __ATOMIC_RELEASE);
    __atomic_store_n(&g_Stop.State, (u32)TalStop_Resuming, __ATOMIC_RELEASE);
    return 0;
}

// ---- registers of a thread that the kernel sent here

struct Registers
{
    SavedFrame& Saved;
    KernelFrame& Kernel;

    // 31 is always 0 here
    u64 Get(u32 i) const { return i < 9 ? Kernel.X[i] : i < 30 ? Saved.X9[i - 9] : i == 30 ? Kernel.Lr : 0; }
    void Set(u32 i, u64 value)
    {
        if (i < 9)
            Kernel.X[i] = value;
        else if (i < 30)
            Saved.X9[i - 9] = value;
        else if (i == 30)
            Kernel.Lr = value;
    }
    u64 GetBase(u32 i) const { return i == 31 ? Kernel.Sp : Get(i); }
    void SetBase(u32 i, u64 value)
    {
        if (i == 31)
            Kernel.Sp = value;
        else
            Set(i, value);
    }
};

// a load or store
struct Access
{
    u64  Address, Base; // what the base register has after it
    u32  Size, Count;   // of each register
    u32  Registers[2];
    u32  BaseRegister;
    bool HasBase, IsLoad, IsVector, IsZero, IsRelease;
    u32  Signed; // 0, or to how many bytes it's extended
};

static s64 Extend(u64 value, u32 bits) { return (s64)(value << (64 - bits)) >> (64 - bits); }

// false for those that are done another way
static bool Decode(u32 code, const Registers& r, Access* out)
{
    Access a = {};
    a.Count = 1;
    a.Registers[0] = code & 31;
    a.BaseRegister = code >> 5 & 31;
    const u64 base = r.GetBase(a.BaseRegister);
    a.IsVector = (code >> 26 & 1) != 0;
    if ((code & 0xFFFFFFE0) == 0xD50B7420) // dc zva
    {
        a.Address = r.Get(code & 31) & ~63ull;
        a.Size = 64;
        a.IsZero = true;
        *out = a;
        return true;
    }
    if ((code & 0x3FFFFC00) == 0x089FFC00 || (code & 0x3FFFFC00) == 0x08DFFC00) // stlr, ldar
    {
        a.Address = base;
        a.Size = 1 << (code >> 30);
        a.IsLoad = (code >> 22 & 1) != 0;
        a.IsRelease = true;
        *out = a;
        return true;
    }
    if ((code & 0x3A000000) == 0x28000000) // pairs
    {
        const u32 opc = code >> 30, mode = code >> 23 & 3;
        if (opc == 3)
            return false;
        a.Size = a.IsVector ? 4 << opc : opc == 2 ? 8 : 4;
        a.IsLoad = (code >> 22 & 1) != 0;
        if (!a.IsVector && opc == 1)
        {
            if (!a.IsLoad)
                return false;
            a.Signed = 8;
        }
        a.Count = 2;
        a.Registers[1] = code >> 10 & 31;
        const s64 offset = Extend(code >> 15 & 0x7F, 7) * a.Size;
        a.Address = mode == 1 ? base : base + offset;
        a.HasBase = mode == 1 || mode == 3;
        a.Base = base + offset;
        *out = a;
        return true;
    }
    if ((code & 0x3A000000) != 0x38000000)
        return false;
    const u32 size_bits = code >> 30, opc = code >> 22 & 3;
    if (a.IsVector)
    {
        a.Size = opc >= 2 ? 16 : 1 << size_bits;
        a.IsLoad = (opc & 1) != 0;
        if (opc >= 2 && size_bits != 0)
            return false;
    }
    else
    {
        a.Size = 1 << size_bits;
        a.IsLoad = opc != 0;
        if (opc >= 2)
        {
            if (size_bits == 3 || (size_bits == 2 && opc == 3))
                return false; // prfm never comes here
            a.Signed = opc == 2 ? 8 : 4;
        }
    }
    if ((code >> 24 & 1) != 0)
        a.Address = base + (code >> 10 & 0xFFF) * a.Size;
    else if ((code >> 21 & 1) == 0)
    {
        const u32 mode = code >> 10 & 3;
        const s64 offset = Extend(code >> 12 & 0x1FF, 9);
        a.Address = mode == 1 ? base : base + offset;
        a.HasBase = mode == 1 || mode == 3;
        a.Base = base + offset;
    }
    else if ((code >> 10 & 3) == 2)
    {
        const u32 option = code >> 13 & 7, shift = (code >> 12 & 1) != 0 ? __builtin_ctz(a.Size) : 0;
        u64 index = r.Get(code >> 16 & 31);
        index = option == 2 ? (u32)index : option == 6 ? (u64)(s64)(s32)index : index;
        a.Address = base + (index << shift);
    }
    else
        return false; // atomics
    *out = a;
    return true;
}

// the game's other threads must not see half of it
static void Copy(volatile void* to, const volatile void* from, u32 size)
{
    if (((u64)to | (u64)from) % size == 0 && size == 1)
        *(volatile u8*)to = *(const volatile u8*)from;
    else if (((u64)to | (u64)from) % size == 0 && size == 2)
        *(volatile u16*)to = *(const volatile u16*)from;
    else if (((u64)to | (u64)from) % size == 0 && size == 4)
        *(volatile u32*)to = *(const volatile u32*)from;
    else if (((u64)to | (u64)from) % size == 0 && size >= 8)
        for (u32 i = 0; i < size / 8; i++)
            ((volatile u64*)to)[i] = ((const volatile u64*)from)[i];
    else
        for (u32 i = 0; i < size; i++)
            ((volatile u8*)to)[i] = ((const volatile u8*)from)[i];
}

static void Run(const Access& a, Registers& r)
{
    if (a.IsZero)
    {
        for (int i = 0; i < 8; i++)
            ((volatile u64*)a.Address)[i] = 0;
        return;
    }
    if (a.IsRelease)
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (u32 i = 0; i < a.Count; i++)
    {
        const u64 address = a.Address + i * a.Size;
        alignas(16) u64 value[2] = {};
        const u32 id = a.Registers[i];
        if (!a.IsLoad)
        {
            value[0] = a.IsVector ? r.Saved.Q[id][0] : r.Get(id);
            value[1] = a.IsVector ? r.Saved.Q[id][1] : 0;
            Copy((void*)address, value, a.Size);
            continue;
        }
        Copy(value, (const void*)address, a.Size);
        if (a.IsVector)
        {
            r.Saved.Q[id][0] = value[0];
            r.Saved.Q[id][1] = value[1];
            continue;
        }
        if (a.Signed != 0)
            value[0] = Extend(value[0], a.Size * 8);
        r.Set(id, a.Signed == 4 ? (u32)value[0] : value[0]);
    }
    if (a.IsRelease)
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (a.HasBase)
        r.SetBase(a.BaseRegister, a.Base);
}

static Result SetPage(const Watch& watch, bool is_open)
{
    return svcSetMemoryPermission((void*)watch.Page, PageSize, is_open ? Perm_Rw : watch.Reads ? Perm_None : Perm_R);
}

// several can be on the same page. then the strictest one counts
static const Watch& GetStrictest(const Watch& watch)
{
    for (const Watch& other : g_Watches)
        if (other.IsOn && other.Page == watch.Page && other.Reads)
            return other;
    return watch;
}

static void AddHit(Watch& watch, const Registers& r, u32 code, u64 address)
{
    TalHit* hit = nullptr;
    for (u32 i = 0; i < watch.HitCount && hit == nullptr; i++)
        if (watch.Hits[i].Pc == r.Kernel.Pc)
            hit = &watch.Hits[i];
    if (hit == nullptr)
    {
        if (watch.HitCount == TalHitCount)
            return;
        hit = &watch.Hits[watch.HitCount];
        hit->Count = 0;
        watch.HitCount++;
    }
    hit->Pc = r.Kernel.Pc;
    hit->Address = address;
    hit->Code = code;
    hit->Count++;
    for (u32 i = 0; i < 31; i++)
        hit->X[i] = r.Get(i);
    hit->Sp = r.Kernel.Sp;
}

static void StopAfter(Watch& watch, u64 pc, u64 address, Registers& r)
{
    static TalStop stop; // only one thread is here
    memset(&stop, 0, sizeof(stop));
    stop.Kind = 1;
    stop.Id = &watch - g_Watches;
    stop.Pc = pc;
    stop.Address = address;
    for (u32 i = 0; i < 31; i++)
        stop.X[i] = r.Get(i);
    stop.Sp = r.Kernel.Sp;
    stop.Flags = r.Kernel.Flags;
    memcpy(stop.Q, r.Saved.Q, sizeof(stop.Q));
    if (!Stop_Wait(&stop, &watch.IsOn))
        return;
    for (u32 i = 0; i < 31; i++)
        r.Set(i, stop.X[i]);
    r.Kernel.Flags = (r.Kernel.Flags & 0x0FFFFFFF) | (stop.Flags & 0xF0000000);
    memcpy(r.Saved.Q, stop.Q, sizeof(stop.Q));
}

// 0 if it isn't because of a watch, then the game's own code for this goes on
extern "C" __attribute__((visibility("hidden"))) u32 Debug_Handle(u64 kind, KernelFrame* kernel, SavedFrame* saved)
{
    // data abort of the program, because of a permission
    if (kind != 0x101 || kernel->Esr >> 26 != 0x24 || (kernel->Esr & 0x3C) != 0x0C)
        return 0;
    const u64 page = kernel->Far & ~(PageSize - 1), pc = kernel->Pc;
    // the kernel ends the game if a thread calls it while the sdk said that it stays on its core
    volatile u16* const pinned = (volatile u16*)((u8*)armGetTls() + 0x100);
    const u16 was_pinned = *pinned;
    *pinned = 0;
    Lock();
    Watch* watch = nullptr;
    for (Watch& other : g_Watches)
        if (other.IsOn && other.Page == page)
            watch = &other;
    if (watch == nullptr)
    {
        // it may have been turned off since then, and works the second time
        MemoryInfo info;
        const bool works = FindMemory(kernel->Far, 1, &info) && (info.perm & Perm_Rw) == Perm_Rw;
        Unlock();
        *pinned = was_pinned;
        return works;
    }
    Registers r = { *saved, *kernel };
    MemoryInfo info;
    const u32 code = FindMemory(pc, 4, &info) ? *(const u32*)pc : 0;
    Access access;
    const bool is_known = Decode(code, r, &access);
    const u64 used = is_known ? access.Address : kernel->Far, used_end = used + (is_known ? access.Size * access.Count : 16);
    Watch* stopped = nullptr;
    for (Watch& other : g_Watches)
        if (other.IsOn && other.Page == page && used < other.End && used_end > other.Start && (other.Reads || !is_known || !access.IsLoad))
        {
            AddHit(other, r, code, used);
            if (other.Stops)
                stopped = &other;
        }
    SetPage(*watch, true);
    if (is_known)
    {
        Run(access, r);
        kernel->Pc += 4;
        SetPage(GetStrictest(*watch), false);
    }
    else
        // the thread does it itself, and until the module's thread closes the page again others aren't seen
        g_IsOpen[watch - g_Watches] = true;
    Unlock();
    if (stopped != nullptr && was_pinned == 0)
        StopAfter(*stopped, pc, used, r);
    *pinned = was_pinned;
    return 1;
}

// ---- for the module's thread

void Watch_Update()
{
    bool any = false;
    for (int i = 0; i < TalWatchCount; i++)
        any |= g_IsOpen[i];
    if (any)
    {
        Lock();
        for (int i = 0; i < TalWatchCount; i++)
        {
            if (g_IsOpen[i] && g_Watches[i].IsOn)
                SetPage(GetStrictest(g_Watches[i]), false);
            g_IsOpen[i] = false;
        }
        Unlock();
    }
    // the pc is gone, so nobody could let the game go on
    if (__atomic_load_n(&g_Stop.State, __ATOMIC_ACQUIRE) == TalStop_Stopped && Now() > __atomic_load_n(&g_LastPoll, __ATOMIC_RELAXED) + AloneNs)
        Stop_Resume(nullptr, 0);
}

// the process starts at its first instruction, and the kernel uses the same place for faults. there it goes through Debug_Enter now
static u32 AddEntry(u64* rets)
{
    if (g_HasEntry)
        return 0;
    MemoryInfo region = {};
    u32 page;
    for (u64 address = 0; R_SUCCEEDED(svcQueryMemory(&region, &page, address)); address = region.addr + region.size)
    {
        if (region.type == MemType_CodeStatic && (region.perm & Perm_X) != 0)
            break;
        if (region.addr + region.size <= address)
            return TalError_NoEntry;
    }
    const u64 entry = region.addr;
    const u32 first = (region.perm & Perm_R) != 0 ? *(const u32*)entry : 0;
    rets[0] = first;
    if ((first & 0xFC000000) != 0x14000000) // b
        return TalError_NoEntry;
    __atomic_store_n(&g_DebugOriginal, entry + ((s64)((u64)first << 38) >> 36), __ATOMIC_RELEASE);
    // ldr x2, Debug_Enter; br x2. the kernel has the thread's x2
    const struct { u32 Load, Jump; u64 Target; } code = { 0x58000042, 0xD61F0040, (u64)Debug_Enter };
    u32 error;
    const u64 at = Code_AddFarJump(entry, &code, sizeof(code), rets, &error);
    if (at == 0)
        return error;
    const u32 jump = 0x14000000 | ((at - entry) >> 2 & 0x3FFFFFF);
    error = Code_Write(entry, &jump, 4, rets);
    g_HasEntry = error == 0;
    return error;
}

u32 Watch_On(const u64* args, u64* rets)
{
    const u64 id = args[0], address = args[1], size = args[2];
    MemoryInfo info;
    if (id >= TalWatchCount || size == 0 || size > PageSize || address / PageSize != (address + size - 1) / PageSize)
        return TalError_BadArgument;
    if (g_Watches[id].IsOn)
        return TalError_InUse;
    const u64 open = Watch_Open(address);
    const bool can_write = FindMemory(address, size, &info) && (info.perm & Perm_Rw) == Perm_Rw;
    Watch_Close(open);
    if (!can_write)
        return TalError_Unreadable;
    // its own data is needed for this
    if (address >= ((u64)&g_Watches & ~(PageSize - 1)) && address < (u64)(&g_Watches + 1))
        return TalError_BadArgument;
    // the instruction that is stopped has to be read, and no command runs then
    if (Code_IsMainHidden())
        return TalError_CantWatch;
    if (const u32 error = AddEntry(rets); error != 0)
        return error;
    __atomic_store_n(&g_LastPoll, Now(), __ATOMIC_RELAXED);
    Lock();
    Watch& watch = g_Watches[id];
    watch.Start = address;
    watch.End = address + size;
    watch.Page = address & ~(PageSize - 1);
    watch.Reads = args[3] != 0;
    watch.Stops = args[4] != 0;
    watch.HitCount = 0;
    watch.IsOn = true;
    const Result rc = SetPage(GetStrictest(watch), false);
    if (R_FAILED(rc))
        watch.IsOn = false;
    Unlock();
    rets[0] = rc;
    return R_FAILED(rc) ? TalError_CantWatch : 0;
}

u32 Watch_Off(u32 id, u64* rets)
{
    if (id == ~0u)
    {
        for (u32 i = 0; i < TalWatchCount; i++)
            Watch_Off(i, rets);
        return 0;
    }
    if (id >= TalWatchCount)
        return TalError_BadArgument;
    Watch& watch = g_Watches[id];
    if (!watch.IsOn)
        return TalError_NotOn;
    Lock();
    watch.IsOn = false;
    g_IsOpen[id] = false;
    const Watch* other = nullptr;
    for (const Watch& w : g_Watches)
        if (w.IsOn && w.Page == watch.Page)
            other = &w;
    rets[0] = other != nullptr ? SetPage(GetStrictest(*other), false) : SetPage(watch, true);
    Unlock();
    return 0;
}

u32 Watch_Copy(u32 id, u8* out, u64* rets)
{
    if (id >= TalWatchCount)
        return TalError_BadArgument;
    Lock();
    rets[0] = g_Watches[id].HitCount;
    memcpy(out, g_Watches[id].Hits, rets[0] * sizeof(TalHit));
    Unlock();
    return 0;
}

u64 Watch_Open(u64 address)
{
    const u64 page = address & ~(PageSize - 1);
    for (const Watch& watch : g_Watches)
        if (watch.IsOn && watch.Page == page)
        {
            Lock();
            SetPage(watch, true);
            return page;
        }
    return 0;
}

void Watch_Close(u64 page)
{
    if (page == 0)
        return;
    for (const Watch& watch : g_Watches)
        if (watch.IsOn && watch.Page == page)
        {
            SetPage(GetStrictest(watch), false);
            break;
        }
    Unlock();
}
