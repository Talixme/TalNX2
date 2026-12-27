// changes the game's code: patches, caves, and traces that show the registers at an instruction.
// a hook only replaces one instruction with a jump, so the game never sees half of a change.
// how instructions are moved is from nx2-imgui's src/mod/hooks.cpp (MIT, capibawa)
#include "ops.h"
#include <kaihen.h>
#include <string.h>

static constexpr u32 SpaceSize = 0x10000, SlotSize = 64;
static constexpr u64 ReuseNs = 100000000; // the game can still be in code that was just turned off

// code can only be put where there already is code. this is the module's own, and never runs before something is written to it
asm(R"(
    .pushsection .text.g_Space, "ax"
    .balign 64
    .global g_Space
    .hidden g_Space
g_Space:
    .zero 0x10000
    .popsection
)");
extern "C" __attribute__((visibility("hidden"))) u8 g_Space[SpaceSize];
extern "C" __attribute__((visibility("hidden"))) void Trace_Enter();

struct Space { u64 Traces; u32 TraceCount; u64 Next, End; };

struct Cave
{
    bool IsOn, IsUsed;
    u64  Hook, Address, OffAt;
    u32  Original, Words, Hash;
};

static struct
{
    Service Ro;
    Result  Error;
    u64     Main, MainSize;
    TalLink* Link;
    // our own, and if that is too far away the zeros at the end of the game's code, and in the page that nx2-flow puts before it
    Space   Spaces[3];
    Cave    Caves[TalCaveCount];
    u64     Slots[TalTraceCount], SlotOffAt[TalTraceCount];
    u32     SlotOriginals[TalTraceCount];
} g_Code;

static TalRecord g_Records[TalTraceCount];
// threads that are in the code of a slot right now, some of them stopped. it can't be used for another place until they left
static u32 g_Inside[TalTraceCount];

static u64 Now() { return armTicksToNs(armGetSystemTick()); }

void Code_Init(TalLink* link, Service ro, Result error)
{
    g_Code.Link = link;
    g_Code.Ro = ro;
    g_Code.Error = error;
    g_Code.Spaces[0] = { (u64)g_Space, TalTraceCount, (u64)g_Space + TalTraceCount * SlotSize, (u64)g_Space + SpaceSize };
}

// the plugin waits for the command that this is a part of, and sees this
static bool AskPlugin(u32 state, u64 address, u64 source, u32 size, u32* result)
{
    TalLink& link = *g_Code.Link;
    link.WriteAddress = address;
    link.WriteSource = source;
    link.WriteSize = size;
    __atomic_store_n(&link.WriteState, state, __ATOMIC_RELEASE);
    const u64 stop_at = Now() + 3000000000;
    while (__atomic_load_n(&link.WriteState, __ATOMIC_ACQUIRE) != TalWrite_Done)
    {
        if (Now() > stop_at)
        {
            link.WriteState = TalWrite_None;
            return false;
        }
        svcSleepThread(200000);
    }
    *result = link.WriteResult;
    link.WriteState = TalWrite_None;
    return true;
}

bool Code_IsHidden(u64 address, u64 size)
{
    MemoryInfo info;
    u32 page;
    return R_SUCCEEDED(svcQueryMemory(&info, &page, address)) && address - info.addr < info.size && size <= info.size - (address - info.addr) &&
        (info.perm & Perm_Rx) == Perm_X && (info.type == MemType_CodeStatic || info.type == MemType_ModuleCodeStatic);
}

bool Code_Read(u64 address, void* out, u32 size)
{
    MemoryInfo info;
    if (FindMemory(address, size, &info))
    {
        memcpy(out, (const void*)address, size);
        return true;
    }
    u32 result;
    return Code_IsHidden(address, size) && AskPlugin(TalWrite_ReadWanted, address, (u64)out, size, &result) && result == 0;
}

// how many bytes at the end are zeros, in the last page
static u64 CountZeros(u64 first, u64 end)
{
    static u32 words[0x400];
    const u64 start = end - first < sizeof(words) ? first : end - sizeof(words);
    const u32 count = (end - start) / 4;
    if (count == 0 || !Code_Read(start, words, count * 4))
        return 0;
    u32 zeros = 0;
    while (zeros < count && words[count - 1 - zeros] == 0)
        zeros++;
    return zeros * 4ull;
}

// zeros that start in the last page before end
static Space FindZeros(u64 first, u64 end)
{
    u64 start = end - CountZeros(first, end);
    start = (start + 16 + SlotSize - 1) / SlotSize * SlotSize;
    if (start + 3 * SlotSize > end)
        return {};
    const u32 traces = (end - start) / SlotSize / 3;
    return { start, traces, start + traces * SlotSize, end };
}

// the first module is the loader, and the second one the game's own code. not at the start, they may not be there yet
static void FindMain()
{
    if (g_Code.Main != 0)
        return;
    MemoryInfo region = {};
    u32 page;
    int modules = 0;
    if (g_Code.Link->Main != 0)
    {
        if (R_FAILED(svcQueryMemory(&region, &page, g_Code.Link->Main)))
            return;
        g_Code.Main = g_Code.Link->Main;
        g_Code.MainSize = region.addr + region.size - g_Code.Main;
        g_Code.Spaces[1] = FindZeros(g_Code.Main, region.addr + region.size);
        g_Code.Spaces[2] = FindZeros(region.addr, g_Code.Main);
        return;
    }
    for (u64 address = 0; R_SUCCEEDED(svcQueryMemory(&region, &page, address)); address = region.addr + region.size)
    {
        if (region.type == MemType_CodeStatic && (region.perm & Perm_X) != 0 && ++modules == 2)
            break;
        if (region.addr + region.size <= address)
            return;
    }
    if (modules != 2)
        return;
    g_Code.Main = region.addr;
    g_Code.MainSize = region.size;
    g_Code.Spaces[1] = FindZeros(region.addr, region.addr + region.size);
}

bool Code_IsMainHidden()
{
    FindMain();
    return g_Code.Main != 0 && Code_IsHidden(g_Code.Main, 4);
}

static bool IsReachable(u64 from, u64 to)
{
    const s64 distance = (s64)(to - from);
    return distance >= -0x8000000 && distance < 0x8000000;
}

static bool IsReachable(const Space& space, u64 near)
{
    return space.End != 0 && IsReachable(near, space.Traces) && IsReachable(near, space.End) && IsReachable(space.Traces, near) && IsReachable(space.End, near);
}

// for a cave. the module's own comes first, the others are small
static Space* FindSpace(u64 near, u64 size)
{
    FindMain();
    for (Space& space : g_Code.Spaces)
        if (IsReachable(space, near) && space.End - space.Next >= size)
            return &space;
    return nullptr;
}

// 0 if there are less traces than that
static u64 FindSlot(u64 near, u32 id)
{
    FindMain();
    if (IsReachable(g_Code.Spaces[0], near))
        return g_Code.Spaces[0].Traces + id * SlotSize;
    for (const Space& space : g_Code.Spaces)
    {
        if (!IsReachable(space, near))
            continue;
        if (id < space.TraceCount)
            return space.Traces + id * SlotSize;
        id -= space.TraceCount;
    }
    return 0;
}

static bool MakeJump(u32* out, u64 from, u64 to, bool is_call = false)
{
    *out = (is_call ? 0x94000000 : 0x14000000) | ((s64)(to - from) >> 2 & 0x3FFFFFF);
    return IsReachable(from, to);
}

static s64 GetNumber(u32 code, int first_bit, int bits) { return (s64)((u64)code << (64 - first_bit - bits)) >> (64 - bits); }

// three words that do the same as the instruction did at from, and then go on at next. some need 8 more bytes, right behind them
static bool Move(u32 (&out)[3], u32 code, u64 from, u64 to, u64 next, u64* literal = nullptr)
{
    static constexpr u32 nop = 0xD503201F;
    out[0] = out[1] = out[2] = nop;
    if ((code & 0xFC000000) == 0x14000000) // b
        return MakeJump(&out[0], to, from + GetNumber(code, 0, 26) * 4);
    // calls that come back to the game itself, so that the place here is free again and the call stack is the real one
    if (literal != nullptr && (code & 0xFC000000) == 0x94000000) // bl
    {
        *literal = next;
        out[0] = 0x58000000 | 3 << 5 | 30; // ldr x30, literal
        return MakeJump(&out[1], to + 4, from + GetNumber(code, 0, 26) * 4);
    }
    if (literal != nullptr && (code & 0xFFFFFC1F) == 0xD63F0000) // blr. x17 is free for this at a call, and allowed where only calls can land
    {
        *literal = next;
        out[0] = 0xAA0003F1 | (code >> 5 & 31) << 16; // mov x17, x
        out[1] = 0x58000000 | 2 << 5 | 30;            // ldr x30, literal
        out[2] = 0xD61F0220;                          // br x17
        return true;
    }
    if ((code & 0xFC000000) == 0x94000000) // bl. it comes back to the second word
        return MakeJump(&out[0], to, from + GetNumber(code, 0, 26) * 4, true) && MakeJump(&out[1], to + 4, next);
    out[0] = code;
    const bool is_test = (code & 0x7E000000) == 0x36000000; // tbz and tbnz
    if (is_test || (code & 0x7E000000) == 0x34000000 || (code & 0xFF000000) == 0x54000000) // cbz and cbnz, b.cond
    {
        const int bits = is_test ? 14 : 19;
        out[0] = (code & ~(((1u << bits) - 1) << 5)) | 2 << 5;
        if (!MakeJump(&out[2], to + 8, from + GetNumber(code, 5, bits) * 4))
            return false;
    }
    else if ((code & 0x9F000000) == 0x90000000) // adrp
    {
        const s64 pages = GetNumber(code, 5, 19) * 4 + (code >> 29 & 3) + (s64)(from >> 12) - (s64)(to >> 12);
        if (pages < -0x100000 || pages >= 0x100000)
            return false;
        out[0] = (code & 0x9F00001F) | (u32)(pages & 3) << 29 | (u32)(pages >> 2 & 0x7FFFF) << 5;
    }
    else if (const u32 load = code >> 30; literal != nullptr && ((code & 0x9F000000) == 0x10000000 || ((code & 0x3F000000) == 0x18000000 && load != 3)))
    {
        // adr, and loads of x and w registers from an address next to the code. the register gets the address first
        const u32 target = code & 31;
        const bool is_address = (code & 0x9F000000) == 0x10000000;
        *literal = is_address ? from + GetNumber(code, 5, 19) * 4 + (code >> 29 & 3) : from + GetNumber(code, 5, 19) * 4;
        out[0] = 0x58000000 | 3 << 5 | target; // ldr x, literal
        if (is_address || target == 31)
            return MakeJump(&out[1], to + 4, next);
        out[1] = (load == 0 ? 0xB9400000 : load == 1 ? 0xF9400000 : 0xB9800000) | target << 5 | target;
        return MakeJump(&out[2], to + 8, next);
    }
    else if ((code & 0x9F000000) == 0x10000000 || (code & 0x3B000000) == 0x18000000)
        return false;
    return MakeJump(&out[1], to + 4, next);
}

static u32 WriteWithPlugin(u64 address, const void* data, u32 size, u64* detail)
{
    u32 result = 0;
    const bool is_done = AskPlugin(TalWrite_Wanted, address, (u64)data, size, &result);
    *detail = result;
    return !is_done || R_FAILED(result) ? TalError_CodeWrite : TalError_None;
}

u32 Code_Write(u64 address, const void* data, u32 size, u64* detail)
{
    if (g_Code.Link->Main != 0)
        return WriteWithPlugin(address, data, size, detail);
    if (R_FAILED(g_Code.Error))
    {
        *detail = g_Code.Error;
        return TalError_CodeWrite;
    }
    KaihenCodeWrite writes[TalInputSize / KAIHEN_CODE_WRITE_MAX_RANGE_SIZE + 1];
    u32 count = 0;
    for (u32 done = 0; done < size; count++)
    {
        const u32 part = size - done < KAIHEN_CODE_WRITE_MAX_RANGE_SIZE ? size - done : KAIHEN_CODE_WRITE_MAX_RANGE_SIZE;
        writes[count] = { address + done, part, 0 };
        done += part;
    }
    const Result rc = kaihenWriteCode(&g_Code.Ro, writes, count, data, size, nullptr);
    if (R_FAILED(rc) && Code_IsHidden(address, 4) && WriteWithPlugin(address, data, size, detail) == 0)
        return 0;
    *detail = rc;
    return R_FAILED(rc) ? TalError_CodeWrite : TalError_None;
}

// a jump out between ldxr and stxr makes the store fail each time
static bool IsInExclusive(u64 address)
{
    static constexpr int most = 32;
    u32 words[most] = {};
    // near the start of the code there are less of them
    if (!Code_Read(address - sizeof(words), words, sizeof(words)))
        for (int i = 1; i <= most && Code_Read(address - i * 4, &words[most - i], 4); i++) {}
    for (int i = 1; i <= most; i++)
    {
        const u32 code = words[most - i];
        if (code == 0)
            return false;
        if (code == 0xD65F03C0) // ret
            return false;
        if ((code & 0x3F000000) == 0x08000000 && (code & 0x00A00000) == 0)
            return (code >> 22 & 1) != 0; // the last one before it is a load
    }
    return false;
}

static u32 CheckHook(u64 address, u32 expected, u64* rets, u32* original)
{
    MemoryInfo info;
    if (address % 4 != 0 || (!Code_IsHidden(address, 4) && (!FindMemory(address, 4, &info) || (info.perm & Perm_X) == 0)) || !Code_Read(address, original, 4))
        return TalError_Unreadable;
    const u32 code = *original;
    for (const Cave& cave : g_Code.Caves)
        if (cave.IsOn && cave.Hook == address)
            return TalError_InUse;
    for (const TalRecord& record : g_Records)
        if (record.IsOn && record.Trace.Address == address)
            return TalError_InUse;
    if (expected != 0 && code != expected)
    {
        rets[0] = code;
        return TalError_Mismatch;
    }
    return IsInExclusive(address) ? TalError_Exclusive : TalError_None;
}

static void WaitForReuse(u64 off_at)
{
    const u64 now = Now();
    if (now < off_at + ReuseNs)
        svcSleepThread(off_at + ReuseNs - now);
}

// ---- caves

u32 Cave_On(const u64* args, const u8* input, u64* rets)
{
    const u64 id = args[0], hook = args[1], count = args[3], reloc_count = args[4];
    static u32 words[0x1000];
    if (id >= TalCaveCount || count == 0 || count > sizeof(words) / 4 || reloc_count > 256 || count * 4 + reloc_count * sizeof(TalReloc) > TalInputSize)
        return TalError_BadArgument;
    Cave& cave = g_Code.Caves[id];
    if (cave.IsOn)
        return TalError_InUse;
    u32 original;
    if (const u32 error = CheckHook(hook, args[2], rets, &original); error != 0)
        return error;
    u32 hash = 2166136261u;
    for (u64 i = 0; i < count * 4 + reloc_count * sizeof(TalReloc); i++)
        hash = (hash ^ input[i]) * 16777619u;
    if (!cave.IsUsed || cave.Hook != hook || cave.Hash != hash || cave.Words != count)
    {
        Space* const space = FindSpace(hook, count * 4);
        if (space == nullptr)
            return TalError_NoSpace;
        cave = { false, true, hook, space->Next, 0, 0, (u32)count, hash };
        space->Next = (space->Next + count * 4 + 15) & ~15ull;
    }
    else
        WaitForReuse(cave.OffAt);
    cave.Original = original;
    memcpy(words, input, count * 4);
    for (u64 i = 0; i < reloc_count; i++)
    {
        TalReloc reloc;
        memcpy(&reloc, input + count * 4 + i * sizeof(reloc), sizeof(reloc));
        const u64 at = cave.Address + reloc.Index * 4ull;
        u32 moved[3];
        if (reloc.Index + (reloc.Kind == TalReloc_Original ? 3 : 1) > count)
            return TalError_BadArgument;
        bool ok = true;
        if (reloc.Kind == TalReloc_Original)
        {
            ok = Move(moved, cave.Original, hook, at, at + 12);
            memcpy(&words[reloc.Index], moved, sizeof(moved));
        }
        else
        {
            const bool is_return = reloc.Kind == TalReloc_Return;
            ok = MakeJump(&words[reloc.Index], at, is_return ? hook + 4 : reloc.Target, !is_return && words[reloc.Index] >> 31 != 0);
        }
        if (!ok)
            return TalError_CantMove;
    }
    u32 jump;
    MakeJump(&jump, hook, cave.Address);
    if (const u32 error = Code_Write(cave.Address, words, count * 4, rets); error != 0)
        return error;
    if (const u32 error = Code_Write(hook, &jump, 4, rets); error != 0)
        return error;
    cave.IsOn = true;
    rets[0] = cave.Address;
    return 0;
}

u32 Cave_Off(u32 id, u64* rets)
{
    if (id >= TalCaveCount)
        return TalError_BadArgument;
    Cave& cave = g_Code.Caves[id];
    if (!cave.IsOn)
        return TalError_NotOn;
    if (const u32 error = Code_Write(cave.Hook, &cave.Original, 4, rets); error != 0)
        return error;
    cave.IsOn = false;
    cave.OffAt = Now();
    return 0;
}

u32 Cave_Set(const u64* args, u64* rets)
{
    if (args[0] >= TalCaveCount || (args[3] != 4 && args[3] != 8))
        return TalError_BadArgument;
    const Cave& cave = g_Code.Caves[args[0]];
    if (!cave.IsOn)
        return TalError_NotOn;
    if (args[1] * 4 + args[3] > cave.Words * 4ull)
        return TalError_BadArgument;
    return Code_Write(cave.Address + args[1] * 4, &args[2], args[3], rets);
}

// ---- traces

// what trace.s saved
struct Frame
{
    u64 X[16], X18, X19[11], Flags, Return; // x19 to x29
    u64 Q[32][2];
    u64 X16, X17, X30, Reserved;
};

static __attribute__((target("general-regs-only"))) u64 GetRegister(const Frame* frame, u32 i)
{
    return i < 16 ? frame->X[i] : i == 16 ? frame->X16 : i == 17 ? frame->X17 : i == 18 ? frame->X18 : i < 30 ? frame->X19[i - 19] : i == 30 ? frame->X30 : (u64)(frame + 1);
}

// with the record's lock
static __attribute__((target("general-regs-only"), optimize("no-tree-loop-distribute-patterns", "no-tree-vectorize"))) void Trace_Log(TalRecord* record, const Frame* frame, u64 used)
{
    record->Matched++;
    if (record->Trace.Base != 255)
        for (int i = 0; i < TalUniqueCount; i++)
            if (record->Uses[i] == used || record->UseHits[i] == 0)
            {
                record->Uses[i] = used;
                record->UseHits[i]++;
                break;
            }
    for (u32 i = 0; i < 31; i++)
        record->X[i] = GetRegister(frame, i);
    record->Sp = (u64)(frame + 1);
    record->Flags = frame->Flags;
    for (int i = 0; i < 32; i++)
        record->D[i] = frame->Q[i][0];
    __atomic_store_n(&record->Lock, 0, __ATOMIC_RELEASE);
}

static void Trace_Stop(TalRecord* record, Frame* frame, u64 used)
{
    TalStop stop = {};
    stop.Id = record - g_Records;
    stop.Pc = record->Trace.Address;
    stop.Address = used;
    for (u32 i = 0; i < 31; i++)
        stop.X[i] = GetRegister(frame, i);
    stop.Sp = (u64)(frame + 1);
    stop.Flags = frame->Flags;
    memcpy(stop.Q, frame->Q, sizeof(stop.Q));
    if (!Stop_Wait(&stop, &record->IsOn))
        return;
    memcpy(frame->X, stop.X, sizeof(frame->X));
    memcpy(frame->X19, stop.X + 19, sizeof(frame->X19));
    frame->X16 = stop.X[16];
    frame->X17 = stop.X[17];
    frame->X30 = stop.X[30];
    frame->Flags = stop.Flags;
    memcpy(frame->Q, stop.Q, sizeof(frame->Q));
}

static __attribute__((target("general-regs-only"))) void Trace_Use(TalRecord* record, Frame* frame)
{
    const TalTrace& trace = record->Trace;
    __atomic_fetch_add(&record->Hits, 1, __ATOMIC_RELAXED);
    u64 used = 0;
    if (trace.Thread != 0 && trace.Thread != (u64)armGetTls())
        return;
    if (trace.Base != 255)
    {
        u64 index = 0;
        if (trace.Index < 31)
        {
            index = GetRegister(frame, trace.Index);
            index = trace.Extend == 1 ? (u32)index : trace.Extend == 2 ? (u64)(s64)(s32)index : index;
        }
        used = GetRegister(frame, trace.Base) + trace.Offset + (index << trace.Shift);
        if (trace.WatchEnd != 0 && (used >= trace.WatchEnd || used + trace.AccessSize <= trace.WatchStart))
            return;
    }
    // if another thread is here right now, one of the two is enough
    const bool has_lock = __atomic_exchange_n(&record->Lock, 1, __ATOMIC_ACQUIRE) == 0;
    if (!has_lock && !trace.Stops)
        return;
    if (has_lock)
        Trace_Log(record, frame, used);
    if (trace.Stops)
        Trace_Stop(record, frame, used);
}

// the game's threads run this, any number of them at once. it's built without the vector registers, trace.s doesn't restore them
extern "C" __attribute__((visibility("hidden"), target("general-regs-only"), optimize("no-tree-loop-distribute-patterns", "no-tree-vectorize"))) void Trace_Handle(TalRecord* record, Frame* frame)
{
    u32& inside = g_Inside[record - g_Records];
    __atomic_fetch_add(&inside, 1, __ATOMIC_RELAXED);
    Trace_Use(record, frame);
    __atomic_store_n(&g_Code.SlotOffAt[record - g_Records], Now(), __ATOMIC_RELAXED);
    __atomic_fetch_sub(&inside, 1, __ATOMIC_RELEASE);
}

u32 Trace_On(u32 id, const TalTrace& trace, u64* rets)
{
    if (id >= TalTraceCount)
        return TalError_BadArgument;
    TalRecord& record = g_Records[id];
    if (record.IsOn)
        return TalError_InUse;
    u32 original;
    if (const u32 error = CheckHook(trace.Address, 0, rets, &original); error != 0)
        return error;
    const u64 slot = FindSlot(trace.Address, id);
    if (slot == 0)
        return TalError_NoSpace;
    // most only pass through, but one that is stopped stays
    for (int i = 0; __atomic_load_n(&g_Inside[id], __ATOMIC_ACQUIRE) != 0; i++)
    {
        if (i == 100)
            return TalError_InUse;
        svcSleepThread(1000000);
    }
    WaitForReuse(g_Code.SlotOffAt[id]);
    // its data first, the game can come here right after the jump is written
    memset(&record, 0, sizeof(record));
    record.Trace = trace;
    struct { u32 Before[7], Moved[3]; u64 Literal, Handler, Record; } code =
    {
        {
            0xA9BE47F0, // stp x16, x17, [sp, #-32]!
            0xF9000BFE, // str x30, [sp, #16]
            0x58000151, // ldr x17, Handler
            0x58000170, // ldr x16, Record
            0xD63F0220, // blr x17
            0xF9400BFE, // ldr x30, [sp, #16]
            0xA8C247F0, // ldp x16, x17, [sp], #32
        },
        {}, 0, (u64)Trace_Enter, (u64)&record,
    };
    static_assert(sizeof(code) == SlotSize);
    if (!Move(code.Moved, original, trace.Address, slot + sizeof(code.Before), trace.Address + 4, &code.Literal))
        return TalError_CantMove;
    u32 jump;
    MakeJump(&jump, trace.Address, slot);
    if (const u32 error = Code_Write(slot, &code, sizeof(code), rets); error != 0)
        return error;
    g_Code.Slots[id] = slot;
    g_Code.SlotOriginals[id] = original;
    record.IsOn = 1; // a thread can be there right after the jump is written
    if (const u32 error = Code_Write(trace.Address, &jump, 4, rets); error != 0)
    {
        record.IsOn = 0;
        return error;
    }
    return 0;
}

u32 Trace_Off(u32 id, u64* rets)
{
    if (id == ~0u)
    {
        u32 result = 0;
        for (u32 i = 0; i < TalTraceCount; i++)
            if (g_Records[i].IsOn)
                if (const u32 error = Trace_Off(i, rets); error != 0)
                    result = error;
        return result;
    }
    if (id >= TalTraceCount)
        return TalError_BadArgument;
    if (!g_Records[id].IsOn)
        return TalError_NotOn;
    if (const u32 error = Code_Write(g_Records[id].Trace.Address, &g_Code.SlotOriginals[id], 4, rets); error != 0)
        return error;
    g_Records[id].IsOn = 0;
    g_Code.SlotOffAt[id] = Now();
    return 0;
}

u32 Trace_Copy(u32 first, u32 count, u8* out)
{
    if (first >= TalTraceCount || count > TalTraceCount - first || count * sizeof(TalRecord) > TalOutputSize)
        return TalError_BadArgument;
    memcpy(out, &g_Records[first], count * sizeof(TalRecord));
    return 0;
}

void Code_Clear(u64* rets)
{
    Trace_Off(~0u, rets);
    for (u32 i = 0; i < TalCaveCount; i++)
        if (g_Code.Caves[i].IsOn)
            Cave_Off(i, rets);
}

void Code_GetInfo(u64* rets)
{
    FindMain();
    // a trace of a single instruction uses the last one, so that one stays free
    for (u32 id = 0; g_Code.Main != 0 && id < TalTraceCount && FindSlot(g_Code.Main, id) != 0; id++)
        rets[2] = id + 1;
    for (const Space& space : g_Code.Spaces)
        if (g_Code.Main != 0 && IsReachable(space, g_Code.Main))
            rets[3] += space.End - space.Next;
    rets[0] = g_Code.Main;
    rets[1] = g_Code.MainSize;
    rets[4] = g_Code.Error;
    rets[5] = sizeof(TalRecord);
}

// a place for a little code that can be reached from there
u64 Code_AddFarJump(u64 near, const void* code, u32 size, u64* rets, u32* error)
{
    MemoryInfo region;
    u32 page;
    *error = TalError_NoSpace;
    if (R_FAILED(svcQueryMemory(&region, &page, near)))
        return 0;
    const u64 start = region.addr + region.size - CountZeros(near, region.addr + region.size);
    // at the end, the start of the zeros is for others
    const u64 at = (region.addr + region.size - size) & ~15ull;
    if (at < start + 16)
        return 0;
    *error = Code_Write(at, code, size, rets);
    return *error == 0 ? at : 0;
}
