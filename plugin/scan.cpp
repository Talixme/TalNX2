#include "scan.h"
#include "engine.h"
#include "nx2-imgui/overlay.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// the plugin has little memory, so each step is a file with blocks. a block is one of these:
//   list    up to ListMax results: u32 distances from the address, values, first values
//   dense   a part of the memory where many are left: a bit for each value, and then all values
//   full    the same without bits, all are results
//   zeros   a full one that only has zeros, which most of the memory is. nothing follows
enum BlockKind : u32 { Block_List, Block_Dense, Block_Full, Block_Zeros };
struct Block
{
    u64 Address;
    u32 Kind, Count;
    u32 Size, Unused; // of the memory
    u64 FirstAt;      // where the first file has the values of this memory. 0 if that's all zeros
};

static constexpr u32 ChunkSize = TalOutputSize, ListMax = TalInputSize / 8;
static constexpr u64 ResultMax = 40000000;
static constexpr int StepMax = 10;
static constexpr char Folder[] = "sdmc:/talnx2/scan";

struct Buffers
{
    alignas(8) u8 Old[ChunkSize], New[ChunkSize], First[ChunkSize];
    alignas(8) u8 Bits[ChunkSize / 8], Keep[ChunkSize];
    TalMatch Matches[TalOutputSize / sizeof(TalMatch)];
    u64 Addresses[ListMax];
    // the list that comes next in the new file
    u32 Distances[ListMax];
    u64 Values[ListMax], Firsts[ListMax];
};

struct Step { u32 File; u64 Count; bool IsUnknown; };

static Mutex g_Lock;
static struct
{
    Buffers*          Memory;
    u64               Pid;
    u32               Type, Kinds, Increment;
    bool              IsLow;
    std::vector<ScanRange> Ranges;
    std::vector<Step> Steps; // the ones for undo, the current one and the ones for redo
    int               Current = -1;
    u32               NextFile;
    // what is running
    enum { Idle, Values, Unknown, Next } Job;
    FILE             *In, *Out, *FirstFile;
    u64               Done, Total, Count;
    size_t            RangeIndex;
    u64               RangeAt;
    u32               Compare;
    u64               Low, High;
    bool              IsNot, FromFirst;
    Block             List;
} g_Scan;

struct Locked
{
    Locked() { mutexLock(&g_Lock); }
    ~Locked() { mutexUnlock(&g_Lock); }
};

static std::string GetPath(u32 file) { return std::string(Folder) + '/' + std::to_string(file) + ".tmp"; }
static u32 GetSize() { return TalSizes[g_Scan.Type]; }

// ---- files

static void CloseFiles()
{
    auto& s = g_Scan;
    for (FILE** f : { &s.In, &s.Out, &s.FirstFile })
    {
        if (*f != nullptr)
            fclose(*f);
        *f = nullptr;
    }
}

static void DropStep(size_t index)
{
    remove(GetPath(g_Scan.Steps[index].File).c_str());
    g_Scan.Steps.erase(g_Scan.Steps.begin() + index);
}

static void Forget()
{
    auto& s = g_Scan;
    CloseFiles();
    if (s.Job != s.Idle)
        remove(GetPath(s.NextFile).c_str());
    while (!s.Steps.empty())
        DropStep(s.Steps.size() - 1);
    s.Job = s.Idle;
    s.Current = -1;
    s.Done = s.Total = s.Count = 0;
}

static bool Write(const void* data, size_t size) { return size == 0 || fwrite(data, 1, size, g_Scan.Out) == size; }
static bool Read(FILE* f, void* data, size_t size) { return size == 0 || fread(data, 1, size, f) == size; }
static const char NoWrite[] = "Can't write to the SD card. Is it full?", NoRead[] = "Can't read the results from the SD card";

static std::string Open()
{
    auto& s = g_Scan;
    if (!Overlay_OpenSdCard())
        return "Can't open the SD card";
    if (s.Memory == nullptr)
        s.Memory = (Buffers*)malloc(sizeof(Buffers));
    if (s.Memory == nullptr)
        return "The plugin has no memory left for this";
    mkdir("sdmc:/talnx2", 0777);
    mkdir(Folder, 0777);
    s.Out = fopen(GetPath(s.NextFile).c_str(), "wb");
    if (s.Out == nullptr)
        return NoWrite;
    setvbuf(s.Out, nullptr, _IOFBF, 0x10000);
    s.List = {};
    s.Done = s.Count = 0;
    return "";
}

static std::string Fail(const std::string& error)
{
    auto& s = g_Scan;
    CloseFiles();
    remove(GetPath(s.NextFile).c_str());
    s.Job = s.Idle;
    s.Count = s.Current >= 0 ? s.Steps[s.Current].Count : 0;
    return error;
}

// ---- values

template <typename F>
static auto WithType(u32 type, F&& f)
{
    switch (type)
    {
    case TalType_U8:  return f((u8)0);
    case TalType_U16: return f((u16)0);
    case TalType_U32: return f((u32)0);
    case TalType_U64: return f((u64)0);
    case TalType_S8:  return f((s8)0);
    case TalType_S16: return f((s16)0);
    case TalType_S32: return f((s32)0);
    case TalType_S64: return f((s64)0);
    case TalType_F32: return f(0.f);
    default:          return f(0.);
    }
}

template <typename T>
static T FromBits(u64 bits)
{
    T value;
    memcpy(&value, &bits, sizeof(T));
    return value;
}

// 1 for each one that stays
template <typename T>
static void Test(const T* now, const T* old, u8* keep, u32 count)
{
    const auto& s = g_Scan;
    const u8 flip = s.IsNot;
    const auto run = [&](auto&& matches)
    {
        for (u32 i = 0; i < count; i++)
            keep[i] = (u8)matches(now[i], old[i]) ^ flip;
    };
    const T low = FromBits<T>(s.Low), high = FromBits<T>(s.High);
    switch (s.Compare)
    {
    case Scan_InRange:   run([=](T a, T) { return (a >= low) & (a <= high); }); break;
    case Scan_Changed:   run([](T a, T b) { return a != b; }); break;
    case Scan_Unchanged: run([](T a, T b) { return a == b; }); break;
    case Scan_Increased: run([](T a, T b) { return a > b; }); break;
    case Scan_Decreased: run([](T a, T b) { return a < b; }); break;
    case Scan_ChangedBy:
        if constexpr (T(0.5) != T(0))
        {
            const double by = FromBits<double>(s.Low);
            run([=](T a, T b) { return fabs((double)a - (double)b - by) < 0.01; });
        }
        else
        {
            const u64 by = s.Low;
            run([=](T a, T b) { return (u64)(s64)a - (u64)(s64)b == by; });
        }
        break;
    default: memset(keep, 1, count); break;
    }
}

template <typename T>
static void TestLow(const T* old, u8* keep, u32 count)
{
    for (u32 i = 0; i < count; i++)
        if constexpr (T(0.5) != T(0))
            keep[i] &= (old[i] >= T(0.001) && old[i] <= T(65535)) || (old[i] <= T(-0.001) && old[i] >= T(-65535));
        else if constexpr (sizeof(T) <= 2)
            keep[i] &= old[i] != 0;
        else if constexpr (T(-1) < T(0))
            keep[i] &= old[i] != 0 && old[i] <= 65535 && old[i] >= -65535;
        else
            keep[i] &= old[i] != 0 && old[i] <= 65535;
}

static bool IsZero(const u8* data, u32 size)
{
    u64 all = 0;
    for (u32 i = 0; i < size; i += 8)
        all |= *(const u64*)(data + i);
    return all == 0;
}

static u64 Load(const u8* data, u32 size)
{
    u64 bits = 0;
    memcpy(&bits, data, size);
    return bits;
}

// ---- the new file

static bool FlushList()
{
    auto& s = g_Scan;
    Block& list = s.List;
    if (list.Count == 0)
        return true;
    const u32 size = GetSize(), count = list.Count;
    list.Kind = Block_List;
    bool ok = Write(&list, sizeof(list)) && Write(s.Memory->Distances, count * 4);
    for (const u64* values : { s.Memory->Values, s.Memory->Firsts })
    {
        // smaller than they are here. never more than Keep has
        u8* packed = s.Memory->Keep;
        for (u32 i = 0; i < count; i++)
            memcpy(packed + i * size, &values[i], size);
        ok = ok && Write(packed, count * size);
    }
    list.Count = 0;
    return ok;
}

static bool AddResult(u64 address, u64 value, u64 first)
{
    auto& s = g_Scan;
    Block& list = s.List;
    if ((list.Count == ListMax || (list.Count != 0 && address - list.Address > 0xFFFFFFFF)) && !FlushList())
        return false;
    if (list.Count == 0)
        list.Address = address;
    s.Memory->Distances[list.Count] = address - list.Address;
    s.Memory->Values[list.Count] = value;
    s.Memory->Firsts[list.Count] = first;
    list.Count++;
    s.Count++;
    return true;
}

// ---- parts of a search

static u32 ReadGame(u64 address, void* out, u32 size)
{
    Command command = { .Op = TalOp_Read, .Args = { address, size }, .Output = out, .OutputSize = size };
    return Engine_Run(command);
}

static std::string FindValues()
{
    auto& s = g_Scan;
    const u64 end = s.Ranges[s.RangeIndex].End;
    Command command = { .Op = TalOp_Scan, .Args = { s.RangeAt, end, s.Type, s.Low, s.High, s.Kinds, s.Increment }, .Output = s.Memory->Matches };
    if (const u32 error = Engine_Run(command); error != 0)
        return GetErrorText(error);
    const u64 next = command.Rets[0] < end ? command.Rets[0] : end;
    if (next <= s.RangeAt)
        return "The search can't go on in this memory";
    for (u32 i = 0; i < command.OutputSize / sizeof(TalMatch); i++)
        if (!AddResult(s.Memory->Matches[i].Address, s.Memory->Matches[i].Value, s.Memory->Matches[i].Value))
            return NoWrite;
    if (s.Count > ResultMax)
        return "There are more than 40 million results. Use a rarer value or a smaller range";
    s.Done += next - s.RangeAt;
    s.RangeAt = next;
    return "";
}

static std::string RememberMemory()
{
    auto& s = g_Scan;
    const u64 left = s.Ranges[s.RangeIndex].End - s.RangeAt;
    const u32 size = left < ChunkSize ? left : ChunkSize;
    if (const u32 error = ReadGame(s.RangeAt, s.Memory->New, size); error != 0)
        return GetErrorText(error);
    Block block = { s.RangeAt, Block_Full, size / GetSize(), size, 0, 0 };
    if (IsZero(s.Memory->New, size))
        block.Kind = Block_Zeros;
    if (!Write(&block, sizeof(block)) || (block.Kind == Block_Full && !Write(s.Memory->New, size)))
        return NoWrite;
    s.Count += block.Count;
    s.Done += size;
    s.RangeAt += size;
    return "";
}

static std::string CompareList(const Block& block)
{
    auto& s = g_Scan;
    Buffers& m = *s.Memory;
    const u32 size = GetSize(), count = block.Count;
    if (count == 0 || count > ListMax)
        return NoRead;
    // the distances are only needed until the addresses are there
    if (!Read(s.In, m.New, count * 4) || !Read(s.In, m.Old, count * size) || !Read(s.In, m.First, count * size))
        return NoRead;
    for (u32 i = 0; i < count; i++)
        m.Addresses[i] = block.Address + ((const u32*)m.New)[i];
    u8* out = (u8*)m.Matches;
    Command command = { .Op = TalOp_Gather, .Args = { count, s.Type }, .Input = m.Addresses, .InputSize = count * 8, .Output = out };
    if (const u32 error = Engine_Run(command); error != 0)
        return GetErrorText(error);
    if (command.OutputSize < count * 9)
        return "The game gave a wrong answer";
    for (u32 i = 0; i < count; i++)
        memcpy(m.New + i * size, out + i * 8, size);
    const u8* was_read = out + count * 8;
    // not the same as Keep, FlushList uses that
    u8* keep = m.Bits;
    WithType(s.Type, [&](auto t) { using T = decltype(t); Test((const T*)m.New, (const T*)(s.FromFirst ? m.First : m.Old), keep, count); });
    for (u32 i = 0; i < count; i++)
        if (keep[i] && was_read[i] && !AddResult(m.Addresses[i], Load(m.New + i * size, size), Load(m.First + i * size, size)))
            return NoWrite;
    s.Done += count * (4 + size * 2);
    return "";
}

static std::string CompareMemory(const Block& block)
{
    auto& s = g_Scan;
    Buffers& m = *s.Memory;
    const u32 size = GetSize(), count = block.Size / size;
    if (block.Size == 0 || block.Size > ChunkSize || block.Size % 8 != 0)
        return NoRead;
    const u32 bit_bytes = (count + 7) / 8;
    const bool is_first = block.Kind != Block_Dense;
    u64 first_at = block.FirstAt;
    if (block.Kind == Block_Dense && !Read(s.In, m.Bits, bit_bytes))
        return NoRead;
    if (block.Kind == Block_Full)
        first_at = ftello(s.In);
    if (block.Kind == Block_Zeros)
        memset(m.Old, 0, block.Size);
    else if (!Read(s.In, m.Old, block.Size))
        return NoRead;
    if (const u32 error = ReadGame(block.Address, m.New, block.Size); error != 0)
        return GetErrorText(error);
    const u8* first = m.Old;
    bool has_first = is_first;
    const auto read_first = [&]
    {
        if (has_first)
            return true;
        has_first = true;
        first = m.First;
        if (first_at == 0)
        {
            memset(m.First, 0, block.Size);
            return true;
        }
        return fseeko(s.FirstFile, first_at, SEEK_SET) == 0 && Read(s.FirstFile, m.First, block.Size);
    };
    if (s.FromFirst && !read_first())
        return NoRead;
    u32 left = 0;
    WithType(s.Type, [&](auto t)
    {
        using T = decltype(t);
        Test((const T*)m.New, (const T*)(s.FromFirst ? first : m.Old), m.Keep, count);
        if (is_first && s.IsLow)
            TestLow((const T*)m.Old, m.Keep, count);
        if (!is_first)
            for (u32 i = 0; i < count; i++)
                m.Keep[i] &= m.Bits[i / 8] >> i % 8 & 1;
        for (u32 i = 0; i < count; i++)
            left += m.Keep[i];
    });
    s.Done += sizeof(Block) + (block.Kind == Block_Zeros ? 0 : block.Size) + (is_first ? 0 : bit_bytes);
    if (left == 0)
        return "";
    if (left > ListMax)
    {
        memset(m.Bits, 0, bit_bytes);
        for (u32 i = 0; i < count; i++)
            m.Bits[i / 8] |= m.Keep[i] << i % 8;
        const Block out = { block.Address, Block_Dense, left, block.Size, 0, first_at };
        if (!FlushList() || !Write(&out, sizeof(out)) || !Write(m.Bits, bit_bytes) || !Write(m.New, block.Size))
            return NoWrite;
        s.Count += left;
        return "";
    }
    if (!read_first())
        return NoRead;
    // Keep is used again when a list is full, so they are taken out of it first
    u32* indexes = (u32*)m.Matches;
    u32 found = 0;
    for (u32 i = 0; i < count; i++)
        if (m.Keep[i])
            indexes[found++] = i;
    for (u32 i = 0; i < found; i++)
        if (!AddResult(block.Address + (u64)indexes[i] * size, Load(m.New + indexes[i] * size, size), Load(first + indexes[i] * size, size)))
            return NoWrite;
    return "";
}

static std::string CompareBlock(bool* is_done)
{
    Block block;
    const size_t size = fread(&block, 1, sizeof(block), g_Scan.In);
    *is_done = size == 0 && feof(g_Scan.In);
    if (*is_done)
        return "";
    if (size != sizeof(block))
        return NoRead;
    return block.Kind == Block_List ? CompareList(block) : CompareMemory(block);
}

// ---- for the server

static std::string StartFirst(u32 type, const ScanRange* ranges, u32 count)
{
    auto& s = g_Scan;
    Forget();
    if (type >= TalType_COUNT)
        return "Wrong type";
    s.Pid = Engine_GetPid();
    s.Type = type;
    s.Ranges.clear();
    s.Total = 0;
    for (u32 i = 0; i < count; i++)
        if (ranges[i].Start < ranges[i].End)
        {
            s.Ranges.push_back(ranges[i]);
            s.Total += ranges[i].End - ranges[i].Start;
        }
    if (s.Ranges.empty())
        return "There is no memory to search in";
    s.RangeIndex = 0;
    s.RangeAt = s.Ranges[0].Start;
    s.NextFile = 0;
    const std::string error = Open();
    return error.empty() ? "" : Fail(error);
}

std::string Scan_Start(u32 type, u64 low, u64 high, u32 step, u32 kinds, const ScanRange* ranges, u32 count)
{
    const Locked locked;
    auto& s = g_Scan;
    if (const std::string error = StartFirst(type, ranges, count); !error.empty())
        return error;
    s.Low = low;
    s.High = high;
    s.Increment = step;
    s.Kinds = kinds;
    s.IsLow = false;
    s.Job = s.Values;
    return "";
}

std::string Scan_StartUnknown(u32 type, bool only_low, const ScanRange* ranges, u32 count)
{
    for (u32 i = 0; i < count; i++)
        if (ranges[i].Start % 8 != 0 || ranges[i].End % 8 != 0)
            return "Wrong range";
    const Locked locked;
    auto& s = g_Scan;
    if (const std::string error = StartFirst(type, ranges, count); !error.empty())
        return error;
    s.IsLow = only_low;
    s.Job = s.Unknown;
    return "";
}

std::string Scan_Next(u32 compare, u64 low, u64 high, bool is_not, bool from_first)
{
    const Locked locked;
    auto& s = g_Scan;
    if (s.Job != s.Idle)
        return "A search is still running";
    if (s.Current < 0 || compare >= Scan_CompareCount)
        return "There is no search to go on with";
    if (Engine_GetPid() != s.Pid)
        return "The game was restarted, so its addresses are others now. Start a new search";
    const Step& step = s.Steps[s.Current];
    // the lowest number that isn't there, so that Scan_End knows all that can be
    const auto is_used = [&](u32 file)
    {
        for (const Step& other : s.Steps)
            if (other.File == file)
                return true;
        return false;
    };
    for (s.NextFile = 0; is_used(s.NextFile);)
        s.NextFile++;
    if (const std::string error = Open(); !error.empty())
        return Fail(error);
    s.In = fopen(GetPath(step.File).c_str(), "rb");
    s.FirstFile = fopen(GetPath(s.Steps[0].File).c_str(), "rb");
    if (s.In == nullptr || s.FirstFile == nullptr)
        return Fail(NoRead);
    setvbuf(s.In, nullptr, _IOFBF, 0x10000);
    fseeko(s.In, 0, SEEK_END);
    s.Total = ftello(s.In);
    fseeko(s.In, 0, SEEK_SET);
    s.Compare = compare;
    s.Low = low;
    s.High = high;
    s.IsNot = is_not;
    s.FromFirst = from_first;
    s.Job = s.Next;
    return "";
}

static std::string Finish()
{
    auto& s = g_Scan;
    bool ok = FlushList();
    ok = fclose(s.Out) == 0 && ok;
    s.Out = nullptr;
    CloseFiles();
    if (!ok)
        return Fail(NoWrite);
    while ((int)s.Steps.size() > s.Current + 1)
        DropStep(s.Steps.size() - 1);
    s.Steps.push_back({ s.NextFile, s.Count, s.Job == s.Unknown });
    // the first one has the first values
    if (s.Steps.size() > StepMax)
        DropStep(1);
    s.Current = s.Steps.size() - 1;
    s.Job = s.Idle;
    s.Done = s.Total;
    return "";
}

std::string Scan_Work(u32 milliseconds)
{
    const Locked locked;
    auto& s = g_Scan;
    const u64 until = armTicksToNs(armGetSystemTick()) + milliseconds * 1000000ull;
    while (s.Job != s.Idle)
    {
        bool is_done = false;
        std::string error;
        if (s.Job == s.Next)
            error = CompareBlock(&is_done);
        else
        {
            error = s.Job == s.Values ? FindValues() : RememberMemory();
            if (error.empty() && s.RangeAt >= s.Ranges[s.RangeIndex].End)
            {
                is_done = ++s.RangeIndex == s.Ranges.size();
                s.RangeAt = is_done ? 0 : s.Ranges[s.RangeIndex].Start;
            }
        }
        if (!error.empty())
            return Fail(error);
        if (is_done)
            return Finish();
        if (armTicksToNs(armGetSystemTick()) >= until)
            break;
    }
    return "";
}

std::string Scan_Go(bool redo)
{
    const Locked locked;
    auto& s = g_Scan;
    const int wanted = s.Current + (redo ? 1 : -1);
    if (s.Job != s.Idle || wanted < 0 || wanted >= (int)s.Steps.size())
        return "There is no step in this direction";
    s.Current = wanted;
    s.Count = s.Steps[wanted].Count;
    return "";
}

void Scan_Cancel()
{
    const Locked locked;
    if (g_Scan.Job != g_Scan.Idle)
        Fail("");
}

void Scan_End()
{
    const Locked locked;
    Forget();
    // also what a plugin before this one left there
    if (Overlay_OpenSdCard())
        for (u32 i = 0; i <= StepMax + 1; i++)
            remove(GetPath(i).c_str());
}

ScanState Scan_GetState()
{
    const Locked locked;
    const auto& s = g_Scan;
    return { s.Done, s.Total, s.Count, s.Job != s.Idle, s.Current >= 0 && s.Steps[s.Current].IsUnknown, s.Current > 0, s.Current >= 0 && s.Current + 1 < (int)s.Steps.size() };
}

std::string Scan_Read(TalMatch* out, u32 max, u32* count)
{
    const Locked locked;
    auto& s = g_Scan;
    *count = 0;
    if (s.Job != s.Idle || s.Current < 0 || s.Steps[s.Current].IsUnknown)
        return "";
    FILE* f = fopen(GetPath(s.Steps[s.Current].File).c_str(), "rb");
    if (f == nullptr)
        return NoRead;
    Buffers& m = *s.Memory;
    const u32 size = GetSize();
    bool ok = true;
    Block block;
    while (ok && *count < max && fread(&block, 1, sizeof(block), f) == sizeof(block))
    {
        if (block.Kind == Block_List)
        {
            ok = block.Count <= ListMax && Read(f, m.New, block.Count * 4) && Read(f, m.Old, block.Count * size) && fseeko(f, block.Count * size, SEEK_CUR) == 0;
            for (u32 i = 0; ok && i < block.Count && *count < max; i++)
                out[(*count)++] = { block.Address + ((const u32*)m.New)[i], Load(m.Old + i * size, size) };
            continue;
        }
        const u32 values = block.Size / size;
        ok = block.Kind == Block_Dense && block.Size <= ChunkSize && Read(f, m.Bits, (values + 7) / 8) && Read(f, m.New, block.Size);
        for (u32 i = 0; ok && i < values && *count < max; i++)
            if (m.Bits[i / 8] >> i % 8 & 1)
                out[(*count)++] = { block.Address + (u64)i * size, Load(m.New + i * size, size) };
    }
    fclose(f);
    return ok ? "" : NoRead;
}
