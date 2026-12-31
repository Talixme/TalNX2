#include "engine.h"
#include "inject.h"
#include "install.h"
#include "nx2-imgui/game.h"
#include "nx2-imgui/overlay.h"
#include <algorithm>
#include <stddef.h>
#include <stdio.h>
#include <kaihen.h>
#include <string.h>

static constexpr u64 TimeoutMs = 4000, OpenMs = 100; // the game may be closed at any time, and then nothing may hold it
static constexpr u32 WriteMax = 0x10000, ReadMax = 0x100000;

// nx2-imgui's leaves out where the stacks can be. in games with 32-bit addresses, their code is there too
struct GameMemory : Game
{
    template<typename F> void Walk(F&& use)
    {
        const auto get = [&](u32 address_id, u32 size_id, u64* start, u64* size)
        {
            if (R_FAILED(svcGetInfo(start, address_id, Process, 0)) || R_FAILED(svcGetInfo(size, size_id, Process, 0)))
                *start = *size = 0;
        };
        u64 starts[3], sizes[3];
        get(InfoType_HeapRegionAddress, InfoType_HeapRegionSize, &starts[0], &sizes[0]);
        get(InfoType_AliasRegionAddress, InfoType_AliasRegionSize, &starts[1], &sizes[1]);
        get(InfoType_StackRegionAddress, InfoType_StackRegionSize, &starts[2], &sizes[2]);
        if (starts[2] >> 32 == 0)
            sizes[2] = 0;
        MemoryInfo region = {};
        for (u64 address = 0;; address = region.addr + region.size)
        {
            for (int i = 0; i < 3; i++)
                if (address - starts[i] < sizes[i])
                    address = starts[i] + sizes[i];
            if (R_FAILED(kaihenQueryApplicationMemory(&Memory, Process, address, &region)) || region.addr + region.size <= address || !use(region))
                return;
        }
    }

    std::vector<GameModule> FindModules()
    {
        std::vector<GameModule> modules;
        Walk([&](const MemoryInfo& region)
        {
            if (region.type == MemType_CodeStatic && (region.perm & Perm_X) != 0)
                modules.push_back({ region.addr, region.addr + region.size, region.addr + region.size, {} });
            else if ((region.type == MemType_CodeStatic || region.type == MemType_CodeMutable) && !modules.empty() && modules.back().End == region.addr)
            {
                modules.back().End += region.size;
                if (region.type == MemType_CodeStatic && region.perm == Perm_R)
                    modules.back().Constants.push_back(region);
            }
            return true;
        });
        return modules;
    }
};

static Mutex g_Lock;
static struct
{
    GameMemory Memory;
    u64      Pid, Link;
    u32      Id;
    bool     IsWaiting; // the last command didn't end in time
    TalLink  Header;
    GameInfo Info;
    bool     HasInfo;
} g_Engine;

static u64 NowMs() { return armTicksToNs(armGetSystemTick()) / 1000000; }

// kaihen only knows processes of games, and only until they end. games without its connection aren't found
static u64 FindGameWithoutPm(u64 last)
{
    static u64 next_search = 0, highest = 0;
    Service memory;
    if (R_FAILED(kaihenOpenProcessMemoryService(&memory)))
        return last;
    const auto is_game = [&](u64 pid)
    {
        Handle process = INVALID_HANDLE;
        if (R_FAILED(kaihenGetApplicationProcess(&memory, pid, &process)))
            return false;
        // closing a game while its handle is open can freeze the console
        svcCloseHandle(process);
        return true;
    };
    u64 found = last != 0 && is_game(last) ? last : 0;
    if (found == 0 && NowMs() >= next_search)
    {
        // they are numbered from 1 since the console started, and this one is never far behind
        u64 own = 0;
        if (R_FAILED(svcGetProcessId(&own, CUR_PROCESS_HANDLE)))
            own = 0;
        highest = std::max({ highest, own, last });
        for (u64 pid = highest + 1024; pid > 0 && found == 0; pid--)
            if (is_game(pid))
                found = pid;
        highest = std::max(highest, found);
        next_search = NowMs() + 2000;
    }
    serviceClose(&memory);
    return found;
}

u64 Engine_GetPid()
{
    static Mutex lock;
    static u64 last = 0;
    mutexLock(&lock);
    u64 pid = 0;
    // not open all the time, the console doesn't have many of these
    Result rc = 1;
    static bool is_taken = false;
    for (int i = 0; i < (is_taken ? 1 : 20) && R_FAILED(rc = pmdmntInitialize()); i++)
        svcSleepThread(5000000);
    if (R_SUCCEEDED(rc))
    {
        if (R_FAILED(pmdmntGetApplicationProcessId(&pid)))
            pid = 0;
        pmdmntExit();
    }
    // ultrahand keeps the last one as long as it runs
    else
        pid = FindGameWithoutPm(last);
    is_taken = R_FAILED(rc);
    last = pid;
    mutexUnlock(&lock);
    return pid;
}

struct Locked
{
    Locked() { mutexLock(&g_Lock); }
    ~Locked() { mutexUnlock(&g_Lock); }
};

// close it with Leave
static u32 Enter()
{
    auto& e = g_Engine;
    const u64 pid = Engine_GetPid();
    if (pid != e.Pid)
    {
        e.Pid = pid;
        e.Link = 0;
        e.IsWaiting = e.HasInfo = false;
        e.Info = {};
    }
    if (pid == 0)
        return TalError_NoGame;
    e.Info.Result = e.Memory.Open(pid);
    if (R_SUCCEEDED(e.Info.Result))
        return TalError_None;
    // without its handle, but the id is enough to add the helper. that opens the game's side of the connection too
    if (e.Info.ProgramId == 0 && R_SUCCEEDED(pmdmntInitialize()))
    {
        if (R_FAILED(pmdmntGetProgramId(&e.Info.ProgramId, pid)))
            e.Info.ProgramId = 0;
        pmdmntExit();
    }
    return TalError_NoAccess;
}

static void Leave()
{
    g_Engine.Memory.Close();
    g_Engine.Memory.Disconnect();
}

// modules of nx2-flow's game loader have another type of memory than those of the console's own
static bool IsCode(const MemoryInfo& region) { return region.type == MemType_CodeStatic || region.type == MemType_ModuleCodeStatic; }
static bool IsData(const MemoryInfo& region) { return region.type == MemType_CodeMutable || region.type == MemType_ModuleCodeMutable; }

// there can be more than one: a folder with a game for the console's own loader has the module in it, and nx2-flow's game loader
// starts that one too, next to its own. there it can't do anything
static u32 Connect()
{
    auto& e = g_Engine;
    if (e.Link != 0)
        return 0;
    u32 error = TalError_NoHelper;
    e.Memory.Walk([&](const MemoryInfo& region)
    {
        TalLink link;
        if (!IsData(region) || (region.perm & Perm_R) == 0 || region.size < sizeof(link) || !e.Memory.Read(region.addr, &link.Magic, sizeof(link.Magic)) || link.Magic != TalMagic)
            return true;
        if (!e.Memory.Read(region.addr, &link, sizeof(link)))
            return true;
        if (link.Version != TalVersion)
        {
            error = TalError_OldHelper;
            return true;
        }
        if (link.ThreadError != 0 || link.Input == 0)
            return true;
        // one that can write code is better
        const bool is_good = link.Main != 0 || link.CodeError == 0;
        if (is_good || e.Link == 0)
        {
            e.Header = link;
            e.Link = region.addr;
            e.Id = link.CommandId;
        }
        return !is_good;
    });
    if (e.Link != 0 && e.Header.Main == 0 && e.Header.CodeError != 0 && e.Memory.FindModules().size() < 2)
        e.Link = 0;
    return e.Link != 0 ? 0 : error;
}

static std::string GetText(const std::vector<u8>& id)
{
    std::string text;
    for (const u8 byte : id)
    {
        static constexpr char digits[] = "0123456789ABCDEF";
        text += digits[byte >> 4];
        text += digits[byte & 15];
    }
    return text;
}

static u64 GetDataStart(const GameModule& module)
{
    u64 end = module.CodeEnd;
    for (const MemoryInfo& region : module.Constants)
        end = std::max(end, region.addr + region.size);
    return end;
}

// what the module knows about a game that nx2-flow started
static void FindFlowModule()
{
    auto& e = g_Engine;
    GameInfo& info = e.Info;
    GameModule main = { e.Header.Main, e.Header.Main, e.Header.Main, {} };
    MemoryInfo region;
    while (R_SUCCEEDED(kaihenQueryApplicationMemory(&e.Memory.Memory, e.Memory.Process, main.End, &region)) && (IsCode(region) || IsData(region)))
    {
        main.End = region.addr + region.size;
        if ((region.perm & Perm_X) != 0)
            main.CodeEnd = main.End;
        else if (IsCode(region))
            main.Constants.push_back(region);
    }
    info.ProgramId = e.Header.Title;
    info.Modules = { {}, { main.Start, main.CodeEnd, GetDataStart(main), main.End, GetText(e.Memory.ReadBuildId(main)) } };
}

// homebrew that runs in the place of the game's rtld, which is always small. nx2-flow's game loader is homebrew. it can be the only
// module, or the title that it runs in still has its own, like civilization 7 does
static bool IsHomebrew(const std::vector<ModuleInfo>& modules)
{
    if (modules.size() == 1)
        return true;
    if (modules.empty() || modules[0].CodeEnd - modules[0].Start < 0x10000)
        return false;
    bool found = false;
    g_Engine.Memory.Walk([&](const MemoryInfo& region)
    {
        found = region.type == MemType_ModuleCodeStatic && (region.perm & Perm_X) != 0;
        return !found;
    });
    return found;
}

static void FindModules()
{
    auto& e = g_Engine;
    if (e.HasInfo)
        return;
    GameInfo& info = e.Info;
    info.Pid = e.Pid;
    if (R_FAILED(svcGetInfo(&info.ProgramId, InfoType_ProgramId, e.Memory.Process, 0)))
        info.ProgramId = 0;
    info.Modules.clear();
    if (e.Link != 0 && e.Header.Main != 0)
        FindFlowModule();
    else for (const GameModule& module : e.Memory.FindModules())
    {
        info.Modules.push_back({ module.Start, module.CodeEnd, GetDataStart(module), module.End, GetText(e.Memory.ReadBuildId(module)) });
    }
    info.IsFromFlow = (e.Link != 0 && e.Header.Main != 0) || IsHomebrew(info.Modules);
    if (info.IsFromFlow && (e.Link == 0 || e.Header.Main == 0))
        info.Modules.resize(1); // the others are of a title that doesn't run
    // the game may still be loading
    if (info.Modules.size() < 2)
        return;
    info.BuildId = info.Modules[1].BuildId.substr(0, 16);
    info.BuildId.resize(16, '0');
    info.Main = info.Modules[1].Start;
    info.MainEnd = info.Modules[1].End;
    e.HasInfo = true;
}

GameInfo Engine_GetInfo()
{
    const Locked locked;
    auto& e = g_Engine;
    u32 error = Enter();
    if (error == 0)
    {
        error = Connect();
        FindModules();
        Leave();
    }
    e.Info.Pid = e.Pid;
    e.Info.Error = error;
    e.Info.Is32Bit = error == 0 && e.Header.Bits == 32;
    return e.Info;
}

static bool WriteAll(u64 address, const void* data, u32 size)
{
    for (u32 done = 0; done < size; done += WriteMax)
        if (!g_Engine.Memory.Write(address + done, (const u8*)data + done, std::min(size - done, WriteMax)))
            return false;
    return true;
}

// the module's code can't do this itself
static void WriteFor(const TalLink& link)
{
    alignas(8) static u8 data[WriteMax];
    auto& memory = g_Engine.Memory;
    struct { u32 State, Result; } done = { TalWrite_Done, 1 };
    if (link.WriteState == TalWrite_ReadWanted)
    {
        done.Result = link.WriteSize != 0 && link.WriteSize <= WriteMax && memory.Read(link.WriteAddress, data, link.WriteSize) && memory.Write(link.WriteSource, data, link.WriteSize) ? 0 : 1;
        memory.Write(g_Engine.Link + offsetof(TalLink, WriteResult), &done.Result, sizeof(done.Result));
        memory.Write(g_Engine.Link + offsetof(TalLink, WriteState), &done.State, sizeof(done.State));
        return;
    }
    for (u64 at = 0; at < link.WriteSize;)
    {
        // each write has to stay in one region, and those of the console take 64 KB at most
        const u64 size = std::min<u64>(link.WriteSize - at, WriteMax);
        if (!memory.Read(link.WriteSource + at, data, size))
            break;
        done.Result = kaihenWriteApplicationMemory(&memory.Memory, memory.Process, link.WriteAddress + at, data, size);
        if (R_FAILED(done.Result))
            break;
        at += size;
    }
    // the result first
    memory.Write(g_Engine.Link + offsetof(TalLink, WriteResult), &done.Result, sizeof(done.Result));
    memory.Write(g_Engine.Link + offsetof(TalLink, WriteState), &done.State, sizeof(done.State));
}

// the game is open before and after
static u32 Wait(u32 id, u64 timeout)
{
    auto& e = g_Engine;
    const u64 start = NowMs();
    while (true)
    {
        TalLink now;
        if (!e.Memory.Read(e.Link, &now, sizeof(now)))
            return TalError_Lost;
        if (now.DoneId == id)
            return 0;
        if (now.WriteState == TalWrite_Wanted || now.WriteState == TalWrite_ReadWanted)
        {
            WriteFor(now);
            continue;
        }
        const u64 waited = NowMs() - start;
        if (waited > timeout)
            return TalError_Timeout;
        if (waited < OpenMs)
        {
            svcSleepThread(500000);
            continue;
        }
        Leave();
        svcSleepThread(30000000);
        if (Engine_GetPid() != e.Pid || R_FAILED(e.Memory.Open(e.Pid)))
            return TalError_NoGame; // and closed
    }
}

static u32 GetOutputSize(const Command& command)
{
    const u64* rets = command.Rets;
    u64 size = 0;
    switch (command.Op)
    {
    case TalOp_Query:     size = rets[1] * sizeof(TalRegion); break;
    case TalOp_Read:      size = rets[0]; break;
    case TalOp_Scan:
    case TalOp_Pointers:  size = rets[1] * sizeof(TalMatch); break;
    case TalOp_Gather:    size = rets[0] * 9; break;
    case TalOp_Pattern:   size = rets[1] * sizeof(u64); break;
    case TalOp_WatchRead: size = rets[0] * sizeof(TalHit); break;
    case TalOp_StopRead:  size = sizeof(TalStop); break;
    case TalOp_TraceRead: size = rets[0] * sizeof(TalRecord); break;
    }
    return std::min<u64>(size, TalOutputSize);
}

static u32 RunOpened(Command& command)
{
    auto& e = g_Engine;
    if (const u32 error = Connect(); error != 0)
        return error;
    if (e.IsWaiting)
    {
        if (const u32 error = Wait(e.Id, OpenMs); error != 0)
            return error;
        e.IsWaiting = false;
    }
    if (command.InputSize > TalInputSize || (command.InputSize != 0 && !WriteAll(e.Header.Input, command.Input, command.InputSize)))
        return TalError_Lost;
    struct { u32 Op, Reserved; u64 Args[8]; } start = { command.Op, 0, {} };
    memcpy(start.Args, command.Args, sizeof(start.Args));
    const u32 id = e.Id + 1;
    if (!e.Memory.Write(e.Link + offsetof(TalLink, Op), &start, sizeof(start)) || !e.Memory.Write(e.Link + offsetof(TalLink, CommandId), &id, sizeof(id)))
        return TalError_Lost;
    e.Id = id;
    if (const u32 error = Wait(id, TimeoutMs); error != 0)
    {
        e.IsWaiting = error == TalError_Timeout;
        return error;
    }
    struct { u64 Rets[8]; u32 Error, DoneId; } end;
    if (!e.Memory.Read(e.Link + offsetof(TalLink, Rets), &end, sizeof(end)))
        return TalError_Lost;
    memcpy(command.Rets, end.Rets, sizeof(end.Rets));
    if (command.Output != nullptr && command.OutputSize == 0 && end.Error == 0)
        command.OutputSize = GetOutputSize(command);
    if (end.Error == 0 && command.OutputSize != 0 && !e.Memory.Read(e.Header.Output, command.Output, std::min(command.OutputSize, TalOutputSize)))
        return TalError_Lost;
    return end.Error;
}

u32 Engine_Run(Command& command)
{
    const Locked locked;
    if (const u32 error = Enter(); error != 0)
        return error;
    const u32 error = RunOpened(command);
    if (error != TalError_NoGame)
        Leave();
    if (error == TalError_Lost)
        g_Engine.Link = 0;
    return error;
}

u32 Engine_ReadDirect(u64 address, void* out, u32 size, u64* missing)
{
    const Locked locked;
    *missing = 0;
    if (const u32 error = Enter(); error != 0)
        return error;
    auto& memory = g_Engine.Memory;
    for (u32 done = 0; done < size;)
    {
        MemoryInfo info = {};
        const u64 at = address + done;
        const bool is_known = R_SUCCEEDED(kaihenQueryApplicationMemory(&memory.Memory, memory.Process, at, &info)) && info.addr + info.size > at;
        const u32 part = is_known ? std::min<u64>({ size - done, info.addr + info.size - at, ReadMax }) : size - done;
        // kaihen can't map a part that the game shares with others right now, so then smaller parts are tried
        if (!is_known || !memory.Read(at, (u8*)out + done, part))
            for (u32 i = 0; i < part; i += 0x1000)
                if (const u32 small = std::min(part - i, 0x1000u); !is_known || info.type == MemType_Unmapped || !memory.Read(at + i, (u8*)out + done + i, small))
                {
                    memset((u8*)out + done + i, 0, small);
                    *missing += small;
                }
        done += part;
    }
    Leave();
    return 0;
}

u32 Engine_WriteDirect(u64 address, const void* data, u32 size)
{
    const Locked locked;
    if (const u32 error = Enter(); error != 0)
        return error;
    const bool ok = WriteAll(address, data, size);
    Leave();
    return ok ? 0 : TalError_Unreadable;
}

u32 Engine_WalkDirect(std::vector<MemoryInfo>* out, size_t most)
{
    const Locked locked;
    if (const u32 error = Enter(); error != 0)
        return error;
    g_Engine.Memory.Walk([&](const MemoryInfo& region)
    {
        if (region.type != MemType_Unmapped)
            out->push_back(region);
        return out->size() < most;
    });
    Leave();
    return 0;
}

void Engine_Stop() { mutexLock(&g_Lock); }
void Engine_Continue() { mutexUnlock(&g_Lock); }

// ---- starts the module in a game that already runs

static constexpr u32 SleepCode = 0xD4000161, ReturnCode = 0xD65F03C0; // svc #0xB; ret
static constexpr u64 LoaderService = 0x6F723A72646C; // "ldr:ro"

struct NxhHeader
{
    char Magic[4];
    u32  Format;
    u64  Title;
    char Version[32];
    u32  Size, Image, Constants, Data, Bss, Entry, Relocs, Unused; // from the start of the page before the image
};

static constexpr int HookCount = 5;
struct InjectPlan
{
    u64 Hooks[HookCount], Jumps[HookCount], Code, State, Target; // a jump is 0 if its hook reaches the code
    int Count;
    InjectArgs Args;
};

static bool IsMine(const NxhHeader& header) { return memcmp(header.Magic, "NXH1", 4) == 0 && header.Format == 1; }

// zeros at the end of code. nothing else uses the last page of a module
static u64 FindZeros(const MemoryInfo& region, u32 size)
{
    static u32 page[0x400];
    const u64 start = region.addr + region.size - sizeof(page);
    if (!g_Engine.Memory.Read(start, page, sizeof(page)))
        return 0;
    u32 first = 0x400;
    while (first > 0 && page[first - 1] == 0)
        first--;
    // the last function may end with zeros
    first = (first + 8 + 3) & ~3u;
    return first < 0x400 && (0x400 - first) * 4 >= size ? start + first * 4 : 0;
}

// a module says where its last variable ends. the rest of that page is free
static u64 FindFreeData(u64 module)
{
    auto& memory = g_Engine.Memory;
    u32 start[2], header[4];
    if (!memory.Read(module, start, sizeof(start)) || start[1] >= 0x10000000 || !memory.Read(module + start[1], header, sizeof(header)) || header[0] != 0x30444F4D) // MOD0
        return 0;
    const u64 end = module + start[1] + (s64)(s32)header[3], free = (end + 15) & ~15ull;
    u64 state[2];
    MemoryInfo region;
    if (end % 0x1000 == 0 || (free & 0xFFF) == 0 || R_FAILED(kaihenQueryApplicationMemory(&memory.Memory, memory.Process, free, &region)) || !IsData(region) || region.perm != Perm_Rw)
        return 0;
    return memory.Read(free, state, sizeof(state)) && state[0] == 0 && state[1] == 0 ? free : 0;
}

static std::string Plan(u64 main, InjectPlan* out)
{
    auto& memory = g_Engine.Memory;
    alignas(8) static u8 data[ReadMax / 4];
    const NxhHeader& header = *(const NxhHeader*)FlowHelperData;
    const u32 code_size = InjectSize + sizeof(InjectArgs), size = 0x1000 + header.Image + header.Bss;
    InjectPlan plan = {};
    int handles = 0;
    u64 last_end = 0, best = ~0ull;
    std::vector<MemoryInfo> regions;
    memory.Walk([&](const MemoryInfo& region)
    {
        if (region.type != MemType_Unmapped && region.type != MemType_Reserved)
            regions.push_back(region);
        return regions.size() < 20000;
    });
    plan.State = FindFreeData(main);
    MemoryInfo hook_regions[HookCount];
    for (const MemoryInfo& region : regions)
    {
        // free memory as close to the game's code as possible, with some space around it
        if (last_end != 0 && region.addr >= last_end + size + 0x400000)
            for (const u64 at : { (last_end + 0x1FFFFF + 0x100000) & ~0xFFFull, (region.addr - size - 0x200000) & ~0xFFFull })
                if (const u64 distance = at > main ? at - main : main - at; at >= last_end + 0x100000 && at + size + 0x100000 <= region.addr && distance < best)
                {
                    best = distance;
                    plan.Target = at;
                }
        last_end = region.addr + region.size;
        const bool is_code = IsCode(region) && (region.perm & Perm_X) != 0, is_data = IsData(region) && (region.perm & Perm_R) != 0;
        if (is_code && plan.State == 0)
            plan.State = FindFreeData(region.addr);
        if (is_code && plan.Code == 0)
            plan.Code = FindZeros(region, code_size);
        for (u64 at = 0; (is_code || is_data) && at < std::min<u64>(region.size, 0x6000000); at += sizeof(data) - 0x100)
        {
            const u32 part = std::min<u64>(sizeof(data), region.size - at);
            if (!memory.Read(region.addr + at, data, part))
                continue;
            // functions that sleep. programs call them all the time
            if (is_code)
            {
                for (u32 i = 0; i + 8 <= part && plan.Count < HookCount; i += 4)
                    if (*(const u32*)&data[i] == SleepCode && *(const u32*)&data[i + 4] == ReturnCode && (plan.Count == 0 || plan.Hooks[plan.Count - 1] != region.addr + at + i))
                    {
                        hook_regions[plan.Count] = region;
                        plan.Hooks[plan.Count++] = region.addr + at + i;
                    }
                continue;
            }
            // the name of the service, with its handle before it in the table of the c library, and behind it in what the loader passes
            for (u32 i = 4; i + 12 <= part; i += 4)
            {
                if (*(const u32*)&data[i] != (u32)LoaderService || *(const u32*)&data[i + 4] != LoaderService >> 32)
                    continue;
                for (const u32 handle : { *(const u32*)&data[i - 4], *(const u32*)&data[i + 8] })
                {
                    bool is_new = handle >= 0x8000 && handle < 0x80000000 && handles < InjectHandles;
                    for (int k = 0; k < handles; k++)
                        is_new &= plan.Args.Handles[k] != handle;
                    if (is_new)
                        plan.Args.Handles[handles++] = handle;
                }
            }
        }
    }
    if (handles == 0)
        return "Can't find the connection to the loader";
    if (plan.Count == 0)
        return "Can't find a function that sleeps";
    if (plan.State == 0)
        return "There is no free data";
    // in very large games all of it is too far away for a jump from the game's code. the module then puts its code into the zeros
    // around the game's own, see FindSpace in helper/code.cpp
    if (plan.Target == 0)
        return "There is no free memory for the module";
    if (plan.Code == 0)
        return "There is no space for the start code";
    int count = 0;
    for (int i = 0; i < plan.Count; i++)
    {
        const s64 distance = plan.Code - plan.Hooks[i];
        u64 jump = 0;
        if (distance >= 0x7FFFF00 || distance <= -0x7FFFF00)
        {
            jump = (FindZeros(hook_regions[i], 48) + 15) & ~15ull;
            if (jump == 0)
                continue;
            // two in the same module
            for (int k = 0; k < count; k++)
                if (plan.Jumps[k] == jump)
                    jump += 16;
            if ((jump & 0xFFF) == 0 || jump + 16 > hook_regions[i].addr + hook_regions[i].size)
                continue;
        }
        plan.Hooks[count] = plan.Hooks[i];
        plan.Jumps[count++] = jump;
    }
    plan.Count = count;
    if (count == 0)
        return "There is no space for a jump";
    plan.Args.State = plan.State;
    plan.Args.Result = plan.State + 8;
    plan.Args.Target = plan.Target;
    plan.Args.Constants = header.Constants;
    plan.Args.Data = header.Data;
    plan.Args.End = size;
    plan.Args.Entry = header.Entry;
    *out = plan;
    return "";
}

// the game must be able to close meanwhile
static bool Pause(u64 ns)
{
    Leave();
    svcSleepThread(ns);
    return Engine_GetPid() == g_Engine.Pid && R_SUCCEEDED(g_Engine.Memory.Open(g_Engine.Pid));
}

// is_open is false if the game closed
static std::string WaitFor(const InjectPlan& plan, u64 wanted, bool* is_open)
{
    static constexpr const char* steps[] = { "The game doesn't answer", "No more memory for the module", "kaiHEN can't map the module", "The module can't start" };
    for (int i = 0; i < 60; i++)
    {
        u64 state[2];
        if (!g_Engine.Memory.Read(plan.State, state, sizeof(state)))
            return "Lost the game";
        if (state[0] == wanted)
            return "";
        if (state[0] == Inject_Failed)
        {
            char text[96];
            snprintf(text, sizeof(text), "%s (0x%x)", steps[std::min<u64>(state[1] >> 32, 3)], (u32)state[1]);
            return text;
        }
        if (!Pause(50000000))
        {
            *is_open = false;
            return "The game was closed";
        }
    }
    return steps[0];
}

static std::string WriteModule(const InjectPlan& plan, u64 main, u64 title)
{
    const NxhHeader& header = *(const NxhHeader*)FlowHelperData;
    std::vector<u8> image(FlowHelperData + sizeof(header), FlowHelperData + sizeof(header) + header.Image);
    const u32* relocs = (const u32*)(FlowHelperData + sizeof(header) + header.Image);
    for (u32 i = 0; i < header.Relocs; i++)
    {
        const u64 value = plan.Target + relocs[i * 2 + 1];
        memcpy(&image[relocs[i * 2] - 0x1000], &value, sizeof(value));
    }
    TalLink* const link = (TalLink*)&image[header.Data - 0x1000];
    if (link->Magic != TalMagic)
        return "The module is broken";
    link->Main = main;
    link->Title = title;
    const u32 parts[] = { 0x1000, header.Constants, header.Data, 0x1000 + header.Image };
    for (int i = 0; i < 3; i++)
        if (!WriteAll(plan.Target + parts[i], &image[parts[i] - 0x1000], parts[i + 1] - parts[i]))
            return "Can't write the module";
    return "";
}

static std::string Inject(u64 main, u64 title)
{
    auto& memory = g_Engine.Memory;
    if (!IsMine(*(const NxhHeader*)FlowHelperData))
        return "The module is broken";
    InjectPlan plan;
    if (const std::string error = Plan(main, &plan); !error.empty())
        return error;
    std::vector<u8> code(InjectData, InjectData + InjectSize);
    code.insert(code.end(), (const u8*)&plan.Args, (const u8*)(&plan.Args + 1));
    const u64 start[] = { Inject_WantsMemory, 0 };
    struct { u32 Load, Jump; u64 To; } jump = { 0x58000050, 0xD61F0200, plan.Code }; // ldr x16, 8; br x16
    if (!memory.Write(plan.Code, code.data(), code.size()) || !memory.Write(plan.State, start, sizeof(start)))
        return "Can't write the start code";
    // all at once, the first thread that sleeps does it
    int count = 0;
    for (; count < plan.Count; count++)
    {
        if (plan.Jumps[count] != 0 && !memory.Write(plan.Jumps[count], &jump, sizeof(jump)))
            break;
        const s64 distance = (plan.Jumps[count] != 0 ? plan.Jumps[count] : plan.Code) - plan.Hooks[count];
        const u32 branch = 0x14000000 | ((distance >> 2) & 0x3FFFFFF);
        if (!memory.Write(plan.Hooks[count], &branch, sizeof(branch)))
            break;
    }
    bool is_open = true;
    std::string error = count == plan.Count ? WaitFor(plan, Inject_HasMemory, &is_open) : "Can't change the code";
    if (error.empty())
        error = WriteModule(plan, main, title);
    if (error.empty())
    {
        const u64 state = Inject_WantsStart;
        error = memory.Write(plan.State, &state, sizeof(state)) ? WaitFor(plan, Inject_Started, &is_open) : "Can't start the module";
    }
    if (!is_open)
        return error;
    // threads can still sleep in the start code for a long time, so that stays
    for (int i = 0; i < count; i++)
        memory.Write(plan.Hooks[i], &SleepCode, sizeof(SleepCode));
    const u64 state[2] = {};
    memory.Write(plan.State, state, sizeof(state));
    return error;
}

std::string Engine_Inject(u64 main, u64 title)
{
    const Locked locked;
    if (const u32 error = Enter(); error != 0)
        return GetErrorText(error);
    if (Connect() == 0)
    {
        Leave();
        return "";
    }
    const std::string error = Inject(main, title);
    if (error != "The game was closed")
        Leave();
    g_Engine.Link = 0;
    g_Engine.HasInfo = false;
    return error;
}

const char* GetErrorText(u32 error)
{
    switch (error)
    {
    case TalError_None:        return "OK";
    case TalError_BadArgument: return "Wrong argument";
    case TalError_Unreadable:  return "Memory can't be read";
    case TalError_CodeWrite:   return "kaiHEN can't change the code";
    case TalError_Mismatch:    return "The game's code is different";
    case TalError_NoSpace:     return "No space for the code";
    case TalError_Exclusive:   return "Can't hook near LDXR/STXR";
    case TalError_CantMove:    return "This instruction can't be moved";
    case TalError_InUse:       return "Already hooked";
    case TalError_NotOn:       return "Not on";
    case TalError_CantWatch:   return "This memory can't be watched";
    case TalError_NoEntry:     return "Can't get the faults of this game";
    case TalError_NoGame:      return "No game is running";
    case TalError_NoAccess:    return "Can't reach this game without the helper";
    case TalError_NoHelper:    return "The helper isn't in this game";
    case TalError_OldHelper:   return "The helper is another version";
    case TalError_Timeout:     return "The game doesn't answer (paused?)";
    case TalError_Lost:        return "Lost the connection to the game";
    default:                   return "Failed";
    }
}
