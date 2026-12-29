// runs commands in the running game, one at a time. any thread can use it
#pragma once
#include "tal_link.h"
#include <string>
#include <vector>

struct ModuleInfo
{
    u64         Start, CodeEnd, DataStart, End; // constants are between code and data
    std::string BuildId;
};

struct GameInfo
{
    u64  Pid, ProgramId;
    u32  Error; // a TalError. TalError_None if commands work
    u32  Result;
    std::vector<ModuleInfo> Modules; // the second one is the game's own code
    std::string BuildId;             // of that one, 16 digits
    u64  Main, MainEnd;
    bool Is32Bit;    // only known while the helper runs
    bool IsFromFlow; // started by nx2-flow's game loader, the program is only the title that it runs in
};

u64      Engine_GetPid();
GameInfo Engine_GetInfo();
struct Command
{
    u32         Op;
    u64         Args[8] = {};
    const void* Input = nullptr;
    u32         InputSize = 0;
    void*       Output = nullptr;
    u32         OutputSize = 0; // 0 for as much as the command has. then it's set, and output needs TalOutputSize
    u64         Rets[8] = {};
};
u32      Engine_Run(Command& command);
// code and data, but not the heap. works without the module in the game
// what can't be read is 0, and missing counts those bytes
u32      Engine_ReadDirect(u64 address, void* out, u32 size, u64* missing);
// memory of kaihen's kind, for the pc if the module isn't there
u32      Engine_WriteDirect(u64 address, const void* data, u32 size);
u32      Engine_WalkDirect(std::vector<MemoryInfo>* out, size_t most);
// starts the module in a game of nx2-flow's game loader that already runs. what is wrong, or nothing
std::string Engine_Inject(u64 main, u64 title);
// no more commands from now on, before the plugin ends
void     Engine_Stop();
void     Engine_Continue();
const char* GetErrorText(u32 error);
