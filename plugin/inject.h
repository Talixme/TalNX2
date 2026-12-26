// how the module gets into a game that already runs, only for nx2-flow's game loader. the plugin replaces the functions that
// sleep for a moment, and the first thread that calls one runs a small piece of code
#pragma once
#include <switch.h>

enum InjectState : u64
{
    Inject_None,
    Inject_WantsMemory = 0x54414C01, // from the plugin
    Inject_GetsMemory,
    Inject_HasMemory,
    Inject_WantsStart, // from the plugin
    Inject_Starts,
    Inject_Started,
    Inject_Failed,
};

enum InjectStep : u32 { InjectStep_None, InjectStep_Heap, InjectStep_Map, InjectStep_Start };

static constexpr int InjectHandles = 4;

// behind the code
struct InjectArgs
{
    u64 State, Result; // where these are. the second one is the step in the upper half, and the result
    u64 Target;        // free memory for the module
    u32 Constants, Data, End, Entry;
    u32 Handles[InjectHandles]; // one of these is ldr:ro
};

extern const u8 InjectData[];
extern const size_t InjectSize;
