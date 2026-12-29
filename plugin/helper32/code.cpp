// patches, caves and traces like in ../helper/code.cpp, for the arm code of 32-bit games. there is no thumb code in them.
// a hook is one b to a place next to the code, and from there ldr pc goes to anywhere
#include "../helper/ops.h"
#include "kaihen32.h"
#include <string.h>

static constexpr u32 SpaceSize = 0x10000, SlotWords = 20;
static constexpr u64 ReuseNs = 100000000; // the game can still be in code that was just turned off
static constexpr u32 LoadPc = 0xE51FF004; // ldr pc, [pc, #-4]
static constexpr u32 Nop = 0xE1A00000;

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

struct Cave
{
    bool IsOn, IsUsed;
    u32  Hook, Address, Entry;
    u64  OffAt;
    u32  Original, Words, Hash;
};

static struct
{
    Service Ro;
    Result  Error;
    TalLink* Link;
    u32     Main, MainSize;
    u32     Next;             // free from here, in the module's own space
    u32     NearNext, NearEnd; // the zeros at the end of the game's code, for hooks that can't reach that
    Cave    Caves[TalCaveCount];
    u32     SlotEntries[TalTraceCount], SlotOriginals[TalTraceCount]; // the entry is only made once
    u64     SlotOffAt[TalTraceCount];
} g_Code;

static TalRecord g_Records[TalTraceCount];
static u32 g_Inside[TalTraceCount]; // threads that are in the code of a slot right now

static u64 Now() { return armTicksToNs(armGetSystemTick()); }

void Code_Init(TalLink* link, Service ro, Result error)
{
    g_Code.Link = link;
    g_Code.Ro = ro;
    g_Code.Error = error;
    g_Code.Next = (u32)g_Space + TalTraceCount * SlotWords * 4;
}

bool Code_IsHidden(u64, u64) { return false; }

bool Code_Read(u64 address, void* out, u32 size)
{
    MemoryInfo info;
    if (!FindMemory(address, size, &info))
        return false;
    memcpy(out, (const void*)(u32)address, size);
    return true;
}

// the first module is the loader, and the second one the game's own code. not at the start, they may not be there yet
static void FindMain()
{
    if (g_Code.Main != 0)
        return;
    MemoryInfo region = {};
    u32 page;
    int modules = 0;
    for (u64 address = 0; R_SUCCEEDED(svcQueryMemory(&region, &page, address)); address = region.addr + region.size)
    {
        if (region.type == MemType_CodeStatic && (region.perm & Perm_X) != 0 && ++modules == 2)
            break;
        if (region.addr + region.size <= address)
            return;
    }
    if (modules != 2)
        return;
    const u32 end = region.addr + region.size;
    u32 start = end;
    while (start > end - 0x1000 && start > region.addr && ((const u32*)start)[-1] == 0)
        start -= 4;
    g_Code.NearNext = (start + 16 + 7) & ~7u;
    g_Code.NearEnd = end;
    g_Code.MainSize = region.size;
    g_Code.Main = region.addr;
}

bool Code_IsMainHidden() { return false; }

static bool MakeJump(u32* out, u32 from, u32 to)
{
    const s32 distance = (s32)(to - from - 8);
    *out = 0xEA000000 | (distance >> 2 & 0xFFFFFF);
    return distance >= -0x2000000 && distance < 0x2000000 && distance % 4 == 0;
}

// three words that do the same as the instruction did at from, and then go on behind them
static bool Move(u32 (&out)[3], u32 code, u32 from)
{
    const u32 condition = code & 0xF0000000;
    const bool is_always = condition == 0xE0000000;
    out[0] = code;
    out[1] = out[2] = Nop;
    if (condition == 0xF0000000)
        return (code & 0xFE000000) == 0xF2000000 || (code & 0xFF000000) == 0xF4000000 || (code & 0xFD70F000) == 0xF550F000; // neon, and pld
    const u32 rn = code >> 16 & 15, rm = code & 15;
    static constexpr u32 skip = 0xEA000000; // b over the last word
    if ((code & 0x0F000000) == 0x0A000000) // b
    {
        out[0] = condition | 0x059FF000; // ldr pc, the last word
        out[1] = skip;
        out[2] = from + 8 + ((s32)(code << 8) >> 6);
        return true;
    }
    if ((code & 0x0F000000) == 0x0B000000) // bl
    {
        out[0] = 0xE28FE004; // add lr, pc, #4
        out[1] = LoadPc;
        out[2] = from + 8 + ((s32)(code << 8) >> 6);
        return is_always;
    }
    if ((code & 0x0F7F0000) == 0x051F0000 && (code >> 12 & 15) != 15) // ldr from an address next to the code. that doesn't change
    {
        const u32 offset = code & 0xFFF;
        const u32 address = (from + 8) + ((code >> 23 & 1) != 0 ? offset : 0 - offset);
        out[0] = 0xE59F0000 | (code & 0xF000);
        out[1] = skip;
        return is_always && Code_Read(address, &out[2], 4);
    }
    if ((code & 0x0FFF0000) == 0x028F0000 || (code & 0x0FFF0000) == 0x024F0000) // adr
    {
        const u32 turn = (code >> 8 & 15) * 2, byte = code & 0xFF;
        const u32 offset = turn == 0 ? byte : byte >> turn | byte << (32 - turn);
        out[0] = 0xE59F0000 | (code & 0xF000);
        out[1] = skip;
        out[2] = from + 8 + ((code & 0x00800000) != 0 ? offset : 0 - offset);
        return is_always && (code >> 12 & 15) != 15;
    }
    const u32 kind = code >> 25 & 7;
    if (kind == 0 && (code & 0x0FFFFFF0) == 0x012FFF10) // bx
        return rm != 15;
    if (kind == 0 && (code & 0x0FFFFFF0) == 0x012FFF30) // blx
    {
        // back to the game itself, for the call stack
        out[0] = 0xE59FE000; // ldr lr, the last word
        out[1] = 0xE12FFF10 | rm;
        out[2] = from + 4;
        return is_always && rm != 14 && rm != 15;
    }
    // the rest only depends on where it is if it uses pc
    if (kind == 3 && (code & 0x10) != 0) // sxtb, ubfx, bfc and so on. 15 has another meaning in these
        return true;
    if ((code & 0x0FFF0FF0) == 0x016F0F10) // clz
        return true;
    if (kind == 0 || kind == 1 || kind == 2 || kind == 3)
    {
        const bool is_move = kind <= 1 && ((code >> 21 & 15) == 13 || (code >> 21 & 15) == 15 || (code & 0x0FB00000) == 0x03000000);
        if (rn == 15 && !is_move)
            return false;
        if ((kind == 0 || kind == 3) && rm == 15)
            return false;
        return true;
    }
    if (kind == 4) // ldm, stm
        return rn != 15 && ((code >> 20 & 1) != 0 || (code & 0x8000) == 0);
    if (kind == 6)
        return rn != 15 || (code & 0x0FE00000) == 0x0C400000;
    if ((code & 0x0F000000) == 0x0D000000)
        return rn != 15;
    return true;
}

u32 Code_Write(u64 address, const void* data, u32 size, u64* detail)
{
    *detail = g_Code.Error;
    if (R_FAILED(g_Code.Error))
        return TalError_CodeWrite;
    static CodeWrite writes[TalInputSize / CodeWriteMax + 1];
    u32 count = 0;
    for (u32 done = 0; done < size; count++)
    {
        const u32 part = size - done < CodeWriteMax ? size - done : CodeWriteMax;
        writes[count] = { address + done, part, 0 };
        done += part;
    }
    const Result rc = Kaihen_WriteCode(&g_Code.Ro, writes, count, data, size);
    *detail = rc;
    return R_FAILED(rc) ? TalError_CodeWrite : TalError_None;
}

// a jump out between ldrex and strex makes the store fail each time
static bool IsInExclusive(u32 address)
{
    for (int i = 1; i <= 32; i++)
    {
        u32 code;
        if (!Code_Read(address - i * 4, &code, 4) || code == 0xE12FFF1E) // bx lr
            return false;
        if ((code & 0x0F800FF0) == 0x01800F90)
            return (code >> 20 & 1) != 0; // the last one before it is a load
    }
    return false;
}

static u32 CheckHook(u32 address, u32 expected, u64* rets, u32* original)
{
    MemoryInfo info;
    if (address % 4 != 0 || !FindMemory(address, 4, &info) || (info.perm & Perm_X) == 0)
        return TalError_Unreadable;
    *original = *(const u32*)address;
    for (const Cave& cave : g_Code.Caves)
        if (cave.IsOn && cave.Hook == address)
            return TalError_InUse;
    for (const TalRecord& record : g_Records)
        if (record.IsOn && record.Trace.Address == address)
            return TalError_InUse;
    if (expected != 0 && *original != expected)
    {
        rets[0] = *original;
        return TalError_Mismatch;
    }
    return IsInExclusive(address) ? TalError_Exclusive : TalError_None;
}

// what b goes to from the hook. the code itself if it can reach it, or two words near the hook that go there
static u32 MakeEntry(u32 hook, u32 code, u32* entry, u64* rets)
{
    u32 jump;
    *entry = code;
    if (MakeJump(&jump, hook, code))
        return 0;
    FindMain();
    if (g_Code.NearEnd - g_Code.NearNext < 8 || g_Code.NearNext >= g_Code.NearEnd || !MakeJump(&jump, hook, g_Code.NearNext))
        return TalError_NoSpace;
    const u32 words[] = { LoadPc, code };
    if (const u32 error = Code_Write(g_Code.NearNext, words, sizeof(words), rets); error != 0)
        return error;
    *entry = g_Code.NearNext;
    g_Code.NearNext += 8;
    return 0;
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
    const u64 id = args[0], count = args[3], reloc_count = args[4];
    const u32 hook = args[1];
    static u32 words[0x1000];
    if (id >= TalCaveCount || args[1] >> 32 != 0 || count == 0 || count > sizeof(words) / 4 || reloc_count > 256 || count * 4 + reloc_count * sizeof(TalReloc) > TalInputSize)
        return TalError_BadArgument;
    Cave& cave = g_Code.Caves[id];
    if (cave.IsOn)
        return TalError_InUse;
    u32 original;
    if (const u32 error = CheckHook(hook, args[2], rets, &original); error != 0)
        return error;
    u32 hash = 2166136261u;
    for (u32 i = 0; i < count * 4 + reloc_count * sizeof(TalReloc); i++)
        hash = (hash ^ input[i]) * 16777619u;
    if (!cave.IsUsed || cave.Hook != hook || cave.Hash != hash || cave.Words != count)
    {
        if ((u32)g_Space + SpaceSize - g_Code.Next < count * 4)
            return TalError_NoSpace;
        u32 entry;
        if (const u32 error = MakeEntry(hook, g_Code.Next, &entry, rets); error != 0)
            return error;
        cave = { false, true, hook, g_Code.Next, entry, 0, 0, (u32)count, hash };
        g_Code.Next = (g_Code.Next + count * 4 + 15) & ~15u;
    }
    else
        WaitForReuse(cave.OffAt);
    cave.Original = original;
    memcpy(words, input, count * 4);
    for (u32 i = 0; i < reloc_count; i++)
    {
        TalReloc reloc;
        memcpy(&reloc, input + count * 4 + i * sizeof(reloc), sizeof(reloc));
        if (reloc.Index + (reloc.Kind == TalReloc_Original ? 3 : 1) > count)
            return TalError_BadArgument;
        if (reloc.Kind == TalReloc_Original)
        {
            u32 moved[3];
            if (!Move(moved, original, hook))
                return TalError_CantMove;
            memcpy(&words[reloc.Index], moved, sizeof(moved));
        }
        else
            words[reloc.Index] = reloc.Kind == TalReloc_Return ? hook + 4 : (u32)reloc.Target;
    }
    u32 jump;
    MakeJump(&jump, hook, cave.Entry);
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

struct Frame { u32 R[13], Lr; }; // sp is behind it

static u32 GetRegister(const Frame* frame, const TalRecord* record, u32 i)
{
    return i < 13 ? frame->R[i] : i == 13 ? (u32)(frame + 1) : i == 14 ? frame->Lr : (u32)record->Trace.Address + 8;
}

// the game's threads run this, any number of them at once. it's built without floating point, so those registers are still the game's
extern "C" __attribute__((visibility("hidden"))) void Trace_Handle(TalRecord* record, const Frame* frame, u32 flags)
{
    const u32 id = record - g_Records;
    __atomic_fetch_add(&g_Inside[id], 1, __ATOMIC_ACQ_REL);
    const TalTrace& trace = record->Trace;
    __atomic_fetch_add(&record->Hits, 1, __ATOMIC_RELAXED);
    u32 used = 0;
    bool matches = true;
    if (trace.Base != 255)
    {
        const u32 index = trace.Index < 16 ? GetRegister(frame, record, trace.Index) << trace.Shift : 0;
        used = GetRegister(frame, record, trace.Base & 15) + (u32)trace.Offset + index;
        matches = trace.WatchEnd == 0 || (used < trace.WatchEnd && used + trace.AccessSize > trace.WatchStart);
    }
    // if another thread is here right now, one of the two is enough
    if (matches && __atomic_exchange_n(&record->Lock, 1, __ATOMIC_ACQUIRE) == 0)
    {
        record->Matched++;
        if (trace.Base != 255)
            for (int i = 0; i < TalUniqueCount; i++)
                if (record->Uses[i] == used || record->UseHits[i] == 0)
                {
                    record->Uses[i] = used;
                    record->UseHits[i]++;
                    break;
                }
        for (u32 i = 0; i < 16; i++)
            record->X[i] = GetRegister(frame, record, i);
        record->Sp = (u32)(frame + 1);
        record->Flags = flags;
        u64* registers = record->D;
        asm volatile(".fpu neon\n vstmia %0!, {d0-d15}\n vstmia %0!, {d16-d31}" : "+r"(registers) : : "memory");
        __atomic_store_n(&record->Lock, 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_Code.SlotOffAt[id], Now(), __ATOMIC_RELAXED);
    __atomic_fetch_sub(&g_Inside[id], 1, __ATOMIC_ACQ_REL);
}

u32 Trace_On(u32 id, const TalTrace& trace, u64* rets)
{
    if (id >= TalTraceCount || trace.Stops || trace.Address >> 32 != 0)
        return TalError_BadArgument;
    TalRecord& record = g_Records[id];
    if (record.IsOn)
        return TalError_InUse;
    const u32 address = trace.Address;
    u32 original, moved[3];
    if (const u32 error = CheckHook(address, 0, rets, &original); error != 0)
        return error;
    if (!Move(moved, original, address))
        return TalError_CantMove;
    for (int i = 0; __atomic_load_n(&g_Inside[id], __ATOMIC_ACQUIRE) != 0; i++)
    {
        if (i == 100)
            return TalError_InUse;
        svcSleepThread(1000000);
    }
    WaitForReuse(g_Code.SlotOffAt[id]);
    memset(&record, 0, sizeof(record));
    record.Trace = trace;
    const u32 slot = (u32)g_Space + id * SlotWords * 4;
    const u32 code[SlotWords] =
    {
        0xE92D5FFF, // push {r0-r12, lr}
        0xE10F4000, // mrs r4, cpsr
        0xE1A0500D, // mov r5, sp
        0xE1A0100D, // mov r1, sp
        0xE1A02004, // mov r2, r4
        0xE3CDD007, // bic sp, sp, #7
        0xE59F0024, // ldr r0, word 17
        0xE59FC024, // ldr r12, word 18
        0xE12FFF3C, // blx r12
        0xE1A0D005, // mov sp, r5
        0xE12CF004, // msr cpsr_fs, r4
        0xE8BD5FFF, // pop {r0-r12, lr}
        moved[0], moved[1], moved[2],
        LoadPc, address + 4,
        (u32)&record, (u32)Trace_Handle, 0,
    };
    // the place near the hook is only for this address, but there are few, so it's used again
    u32 jump, entry = slot;
    if (!MakeJump(&jump, address, slot))
    {
        entry = g_Code.SlotEntries[id];
        if (entry == 0 || !MakeJump(&jump, address, entry))
        {
            if (const u32 error = MakeEntry(address, slot, &entry, rets); error != 0)
                return error;
            g_Code.SlotEntries[id] = entry;
        }
        MakeJump(&jump, address, entry);
    }
    if (const u32 error = Code_Write(slot, code, sizeof(code), rets); error != 0)
        return error;
    g_Code.SlotOriginals[id] = original;
    record.IsOn = 1; // a thread can be there right after the jump is written
    if (const u32 error = Code_Write(address, &jump, 4, rets); error != 0)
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
    rets[0] = g_Code.Main;
    rets[1] = g_Code.MainSize;
    // hooks that are too far away need 8 bytes each near the code
    u32 jump;
    const bool reaches = g_Code.Main != 0 && MakeJump(&jump, g_Code.Main, (u32)g_Space + SpaceSize) && MakeJump(&jump, (u32)g_Space, g_Code.Main);
    const u32 near = g_Code.NearEnd > g_Code.NearNext ? (g_Code.NearEnd - g_Code.NearNext) / 8 : 0;
    rets[2] = reaches || near > TalTraceCount * 2 ? TalTraceCount : near / 2;
    rets[3] = (u32)g_Space + SpaceSize - g_Code.Next;
    rets[4] = g_Code.Error;
    rets[5] = sizeof(TalRecord);
}

// ---- breakpoints and watched memory aren't there yet

u32  Watch_On(const u64*, u64*) { return TalError_BadArgument; }
u32  Watch_Off(u32 id, u64*) { return id == ~0u ? TalError_None : TalError_NotOn; }
u32  Watch_Copy(u32, u8*, u64* rets) { rets[0] = 0; return 0; }
u64  Watch_Open(u64) { return 0; }
void Watch_Close(u64) {}
void Stop_Copy(TalStop* out) { memset(out, 0, sizeof(*out)); }
u32  Stop_Resume(const TalStop*, u64) { return 0; }
