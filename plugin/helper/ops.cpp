// runs what the plugin asks for, inside of the game. every command ends after a short time and says where to go on
#include "ops.h"
#include <string.h>

alignas(64) u8 g_Input[TalInputSize];
alignas(64) u8 g_Output[TalOutputSize];
static TalFreeze g_Freezes[TalFreezeCount];
static u64 g_OwnStart, g_OwnEnd;

// small, because the game crashes if it gives back the chunk that is searched right now
static constexpr u64 ChunkSize = 0x4000, PageSize = 0x1000;
static constexpr u64 MaxNs = 60000000;
static constexpr int BlockSize = 64;
static constexpr u32 PointerSize = sizeof(uintptr_t); // 32-bit games have smaller ones

static u64 Now() { return armTicksToNs(armGetSystemTick()); }

bool FindMemory(u64 address, u64 size, MemoryInfo* out)
{
    u32 page;
    return R_SUCCEEDED(svcQueryMemory(out, &page, address)) && address - out->addr < out->size && size <= out->size - (address - out->addr) &&
        (out->perm & Perm_R) != 0 && (out->attr & MemAttr_IsUncached) == 0 && out->type != MemType_Io && out->type != MemType_Unmapped;
}

static u32 GetKind(const MemoryInfo& info)
{
    if ((info.perm & Perm_R) == 0 || (info.attr & MemAttr_IsUncached) != 0)
        return 0;
    const bool can_write = (info.perm & Perm_Rw) == Perm_Rw;
    if (info.type == MemType_Heap)
        return can_write ? TalScan_Heap : 0;
    if (info.type == MemType_CodeMutable || info.type == MemType_ModuleCodeMutable)
        return can_write ? TalScan_Data : TalScan_Constants;
    if (info.type == MemType_CodeStatic || info.type == MemType_ModuleCodeStatic)
        return (info.perm & Perm_X) != 0 ? TalScan_Code : TalScan_Constants;
    return 0;
}

// calls use(address, size) for each chunk of the wanted memory until it returns false or the time is up. returns where to go on
template<typename F> static u64 Walk(u64 address, u64 end, u32 kinds, u64* searched, F&& use, bool with_hidden = false)
{
    const u64 stop_at = Now() + MaxNs;
    while (address < end)
    {
        // asks again for each chunk, the game can give memory back
        MemoryInfo info;
        u32 page;
        if (R_FAILED(svcQueryMemory(&info, &page, address)) || info.addr + info.size <= address)
            return end;
        u64 region_end = info.addr + info.size;
        const bool is_own = info.addr < g_OwnEnd && region_end > g_OwnStart;
        const bool is_hidden = with_hidden && (kinds & TalScan_Code) != 0 && Code_IsHidden(address, 4);
        if ((!is_hidden && (GetKind(info) & kinds) == 0) || is_own)
        {
            address = region_end;
            continue;
        }
        if (region_end > end)
            region_end = end;
        const u64 size = region_end - address < ChunkSize ? region_end - address : ChunkSize;
        if (!use(address, size, region_end))
            return address;
        address += size;
        *searched += size;
        if (Now() > stop_at)
            return address < end ? address : end;
    }
    return end;
}

// readable can be a bit more than the size, for values that start in this chunk and end behind it
template<typename T> static u32 ScanChunk(u64 address, u64 size, u64 readable, u64 low_bits, u64 high_bits, u32 step, TalMatch* out)
{
    T low, high;
    memcpy(&low, &low_bits, sizeof(T));
    memcpy(&high, &high_bits, sizeof(T));
    u32 count = 0;
    const auto add = [&](u64 at, T value)
    {
        out[count] = { at, 0 };
        memcpy(&out[count++].Value, &value, sizeof(T));
    };
    if (step < sizeof(T))
    {
        for (u64 i = 0; i < size && i + sizeof(T) <= readable; i += step)
        {
            T value;
            memcpy(&value, (const void*)(address + i), sizeof(T));
            if (value >= low && value <= high)
                add(address + i, value);
        }
        return count;
    }
    const T* values = (const T*)address;
    const u64 total = size / sizeof(T);
    for (u64 i = 0; i < total; i += BlockSize)
    {
        const u64 n = total - i < BlockSize ? total - i : BlockSize;
        // most blocks have nothing, and this part is fast
        u32 found = 0;
        for (u64 j = 0; j < n; j++)
            found |= (values[i + j] >= low) & (values[i + j] <= high);
        for (u64 j = 0; found && j < n; j++)
        {
            const T value = values[i + j];
            if (value >= low && value <= high)
                add(address + (i + j) * sizeof(T), value);
        }
    }
    return count;
}

static u32 ScanChunk(u32 type, u64 address, u64 size, u64 readable, u64 low, u64 high, u32 step, TalMatch* out)
{
    switch (type)
    {
    case TalType_U8:  return ScanChunk<u8>(address, size, readable, low, high, step, out);
    case TalType_U16: return ScanChunk<u16>(address, size, readable, low, high, step, out);
    case TalType_U32: return ScanChunk<u32>(address, size, readable, low, high, step, out);
    case TalType_U64: return ScanChunk<u64>(address, size, readable, low, high, step, out);
    case TalType_S8:  return ScanChunk<s8>(address, size, readable, low, high, step, out);
    case TalType_S16: return ScanChunk<s16>(address, size, readable, low, high, step, out);
    case TalType_S32: return ScanChunk<s32>(address, size, readable, low, high, step, out);
    case TalType_S64: return ScanChunk<s64>(address, size, readable, low, high, step, out);
    case TalType_F32: return ScanChunk<float>(address, size, readable, low, high, step, out);
    default:          return ScanChunk<double>(address, size, readable, low, high, step, out);
    }
}

static u32 Scan(const u64* args, u64* rets)
{
    const u32 type = args[2], step = args[6];
    if (type >= TalType_COUNT || step == 0 || args[0] % TalSizes[type] % step != 0)
        return TalError_BadArgument;
    static constexpr u32 capacity = TalOutputSize / sizeof(TalMatch);
    TalMatch* out = (TalMatch*)g_Output;
    const u32 used_step = step < TalSizes[type] ? step : TalSizes[type];
    u32 count = 0;
    rets[0] = Walk(args[0], args[1], args[5], &rets[2], [&](u64 address, u64 size, u64 region_end)
    {
        // a chunk may not fit completely. smaller parts always do
        static constexpr u64 part = 0x1000;
        if (capacity - count < size / used_step)
            return false;
        for (u64 i = 0; i < size; i += part)
            count += ScanChunk(type, address + i, size - i < part ? size - i : part, region_end - address - i, args[3], args[4], step, out + count);
        return true;
    });
    rets[1] = count;
    return 0;
}

static u32 FindPattern(const u64* args, u64* rets)
{
    const u64 length = args[2];
    if (length == 0 || length > 256)
        return TalError_BadArgument;
    const u8* bytes = g_Input, *masks = g_Input + length;
    // the longest search starts at a byte that has to match
    u64 first = 0;
    while (first < length && masks[first] != 0xFF)
        first++;
    if (first == length)
        return TalError_BadArgument;
    static constexpr u32 capacity = TalOutputSize / sizeof(u64);
    u64* out = (u64*)g_Output;
    u32 count = 0;
    rets[0] = Walk(args[0], args[1], args[3], &rets[2], [&](u64 address, u64 size, u64 region_end)
    {
        if (count + size > capacity)
            return false;
        const u8* data = (const u8*)address;
        const u64 left = region_end - address;
        if (Code_IsHidden(address, 4))
        {
            alignas(8) static u8 code[ChunkSize + 256];
            if (!Code_Read(address, code, left < size + length ? left : size + length))
                return true;
            data = code;
        }
        const u64 starts = left < length ? 0 : left - length + 1 < size ? left - length + 1 : size;
        for (u64 i = 0; i < starts; i++)
        {
            const u8* found = (const u8*)memchr(data + i + first, bytes[first], starts - i);
            if (found == nullptr)
                break;
            i = found - data - first;
            u64 j = 0;
            while (j < length && ((data[i + j] ^ bytes[j]) & masks[j]) == 0)
                j++;
            if (j == length)
                out[count++] = address + i;
        }
        return true;
    }, true);
    rets[1] = count;
    return 0;
}

static u32 FindPointers(const u64* args, u64* rets)
{
    const u64 target_count = args[2], range = args[3];
    if (target_count == 0 || target_count > TalInputSize / 8 || args[0] % PointerSize != 0)
        return TalError_BadArgument;
    const u64* targets = (const u64*)g_Input;
    const u64 lowest = targets[0] - range, highest = targets[target_count - 1];
    static constexpr u32 capacity = TalOutputSize / sizeof(TalMatch);
    TalMatch* out = (TalMatch*)g_Output;
    u32 count = 0;
    rets[0] = Walk(args[0], args[1], args[4], &rets[2], [&](u64 address, u64 size, u64)
    {
        const uintptr_t* values = (const uintptr_t*)address;
        const u64 total = size / PointerSize;
        if (count + total > capacity)
            return false;
        for (u64 i = 0; i < total; i++)
        {
            const u64 value = values[i];
            if (value < lowest || value > highest)
                continue;
            // the first target that isn't below it
            u64 begin = 0, end = target_count;
            while (begin < end)
            {
                const u64 middle = (begin + end) / 2;
                if (targets[middle] < value)
                    begin = middle + 1;
                else
                    end = middle;
            }
            if (begin < target_count && targets[begin] - value <= range)
                out[count++] = { address + i * PointerSize, value };
        }
        return true;
    });
    rets[1] = count;
    return 0;
}

static void Read(u64 address, u64 size, u64* rets)
{
    MemoryInfo info = {};
    for (u64 done = 0; done < size;)
    {
        const u64 at = address + done, page_left = PageSize - at % PageSize;
        const u64 part = size - done < page_left ? size - done : page_left;
        if (FindMemory(at, part, &info))
            memcpy(g_Output + done, (const void*)at, part);
        else if (!Code_IsHidden(at, part) || !Code_Read(at, g_Output + done, part))
        {
            memset(g_Output + done, 0, part);
            rets[1]++;
        }
        done += part;
    }
}

static void Store(u64 address, u64 value, u32 size)
{
    // the game must not see half of it
    if (address % size != 0)
        memcpy((void*)address, &value, size);
    else if (size == 1)
        *(volatile u8*)address = value;
    else if (size == 2)
        *(volatile u16*)address = value;
    else if (size == 4)
        *(volatile u32*)address = value;
    else
        *(volatile u64*)address = value;
}

static u32 Write(u64 address, u64 size, u64* rets)
{
    MemoryInfo info;
    const bool is_hidden = Code_IsHidden(address, size);
    if (!is_hidden && !FindMemory(address, size, &info))
        return TalError_Unreadable;
    if (is_hidden || (info.perm & Perm_W) == 0)
        return Code_Write(address, g_Input, size, rets);
    if (size == 1 || size == 2 || size == 4 || size == 8)
    {
        u64 value = 0;
        memcpy(&value, g_Input, size);
        Store(address, value, size);
    }
    else
        memcpy((void*)address, g_Input, size);
    return 0;
}

static u32 Query(u64 address, u64* rets)
{
    static constexpr u32 capacity = TalOutputSize / sizeof(TalRegion);
    TalRegion* out = (TalRegion*)g_Output;
    u32 count = 0;
    while (count < capacity)
    {
        MemoryInfo info;
        u32 page;
        if (R_FAILED(svcQueryMemory(&info, &page, address)) || info.addr + info.size <= address)
        {
            address = 0; // the end
            break;
        }
        if (info.type != MemType_Unmapped)
            out[count++] = { info.addr, info.size, info.type, info.attr, info.perm, Code_IsHidden(info.addr, 4) ? (u32)TalScan_Code : GetKind(info) };
        address = info.addr + info.size;
    }
    rets[0] = address;
    rets[1] = count;
    return 0;
}

static u32 Gather(u64 count, u32 type, u64* rets)
{
    if (type >= TalType_COUNT || count > TalInputSize / 8)
        return TalError_BadArgument;
    const u64* addresses = (const u64*)g_Input;
    u64* values = (u64*)g_Output;
    u8* is_read = g_Output + count * 8;
    const u32 size = TalSizes[type];
    MemoryInfo info;
    // they are mostly in order, so many of them are in the same page
    u64 known_page = ~0ull;
    bool can_read = false;
    for (u64 i = 0; i < count; i++)
    {
        const u64 address = addresses[i];
        const bool crosses = address % PageSize + size > PageSize;
        if (crosses || address / PageSize != known_page || i % 256 == 0)
        {
            can_read = FindMemory(address, size, &info);
            known_page = crosses ? ~0ull : address / PageSize;
        }
        values[i] = 0;
        is_read[i] = can_read;
        if (can_read)
            memcpy(&values[i], (const void*)address, size);
    }
    rets[0] = count;
    return 0;
}

static u64 Resolve(const TalFreeze& freeze)
{
    u64 address = freeze.Base;
    MemoryInfo info;
    for (u32 i = 0; i < freeze.Depth && i < 8; i++)
    {
        if (address % PointerSize != 0 || !FindMemory(address, PointerSize, &info))
            return 0;
        address = *(const volatile uintptr_t*)address;
        if (address == 0)
            return 0;
        address += freeze.Offsets[i];
    }
    return address;
}

void Ops_Freeze()
{
    for (const TalFreeze& freeze : g_Freezes)
    {
        if (!freeze.IsOn || freeze.Type >= TalType_COUNT)
            continue;
        const u64 address = Resolve(freeze);
        MemoryInfo info;
        if (address == 0)
            continue;
        const u64 page = Watch_Open(address);
        if (FindMemory(address, TalSizes[freeze.Type], &info) && (info.perm & Perm_W) != 0)
            Store(address, freeze.Value, TalSizes[freeze.Type]);
        Watch_Close(page);
    }
}

void Ops_Init(TalLink* link, Service ro, Result error)
{
    MemoryInfo info;
    u32 page;
    if (R_SUCCEEDED(svcQueryMemory(&info, &page, (u64)link)))
    {
        g_OwnStart = info.addr;
        g_OwnEnd = info.addr + info.size;
    }
    link->Input = (u64)g_Input;
    link->Output = (u64)g_Output;
    link->CodeError = error;
    Code_Init(link, ro, error);
}

void Ops_Run(TalLink* link)
{
    u64 args[8], rets[8] = {};
    memcpy(args, link->Args, sizeof(args));
    u32 error = TalError_BadArgument;
    TalFreeze freeze;
    TalTrace trace;
    switch (link->Op)
    {
    case TalOp_Info: Code_GetInfo(rets); error = 0; break;
    case TalOp_Query: error = Query(args[0], rets); break;
    case TalOp_Read:
        if (args[1] <= TalOutputSize)
        {
            const u64 page = Watch_Open(args[0]);
            Read(args[0], args[1], rets);
            Watch_Close(page);
            rets[0] = args[1];
            error = 0;
        }
        break;
    case TalOp_Write:
        if (args[1] != 0 && args[1] <= TalInputSize)
        {
            const u64 page = Watch_Open(args[0]);
            error = Write(args[0], args[1], rets);
            Watch_Close(page);
        }
        break;
    case TalOp_Scan: error = Scan(args, rets); break;
    case TalOp_Gather: error = Gather(args[0], args[1], rets); break;
    case TalOp_Pattern: error = FindPattern(args, rets); break;
    case TalOp_Pointers: error = FindPointers(args, rets); break;
    case TalOp_Freeze:
        if (args[0] < TalFreezeCount)
        {
            memcpy(&g_Freezes[args[0]], g_Input, sizeof(TalFreeze));
            error = 0;
        }
        break;
    case TalOp_Resolve:
        memcpy(&freeze, g_Input, sizeof(freeze));
        rets[0] = Resolve(freeze);
        error = 0;
        break;
    case TalOp_CaveOn: error = Cave_On(args, g_Input, rets); break;
    case TalOp_CaveOff: error = Cave_Off(args[0], rets); break;
    case TalOp_CaveSet: error = Cave_Set(args, rets); break;
    case TalOp_TraceOn:
        memcpy(&trace, g_Input, sizeof(trace));
        error = Trace_On(args[0], trace, rets);
        break;
    case TalOp_TraceOff: error = Trace_Off(args[0], rets); break;
    case TalOp_TraceRead: error = Trace_Copy(args[0], args[1], g_Output); rets[0] = args[1]; break;
    case TalOp_Clear:
        memset(g_Freezes, 0, sizeof(g_Freezes));
        Watch_Off(~0u, rets);
        Code_Clear(rets);
        Stop_Resume(nullptr, 0);
        error = 0;
        break;
    case TalOp_WatchOn: error = Watch_On(args, rets); break;
    case TalOp_WatchOff: error = Watch_Off(args[0], rets); break;
    case TalOp_WatchRead: error = Watch_Copy(args[0], g_Output, rets); break;
    case TalOp_StopRead: Stop_Copy((TalStop*)g_Output); error = 0; break;
    case TalOp_Resume: error = Stop_Resume(args[0] != 0 ? (const TalStop*)g_Input : nullptr, args[1]); break;
    }
    memcpy(link->Rets, rets, sizeof(rets));
    link->Error = error;
}
