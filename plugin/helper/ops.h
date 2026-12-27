#pragma once
#include "../tal_link.h"

extern u8 g_Input[TalInputSize], g_Output[TalOutputSize];
void Ops_Init(TalLink* link, Service ro, Result error);
void Ops_Run(TalLink* link);
void Ops_Freeze();

// code.cpp
void Code_Init(TalLink* link, Service ro, Result error);
u32  Code_Write(u64 address, const void* data, u32 size, u64* detail);
void Code_GetInfo(u64* rets);
u32  Cave_On(const u64* args, const u8* input, u64* rets);
u32  Cave_Off(u32 id, u64* rets);
u32  Cave_Set(const u64* args, u64* rets);
u32  Trace_On(u32 id, const TalTrace& trace, u64* rets);
u32  Trace_Off(u32 id, u64* rets);
u32  Trace_Copy(u32 first, u32 count, u8* out);
void Code_Clear(u64* rets);

// debug.cpp
u32  Watch_On(const u64* args, u64* rets);
u32  Watch_Off(u32 id, u64* rets);
u32  Watch_Copy(u32 id, u8* out, u64* rets);
void Watch_Update(); // all the time, from the module's thread
void Stop_Copy(TalStop* out);
u32  Stop_Resume(const TalStop* registers, u64 thread);
// keeps the thread here until the pc lets it go, but not if is_on isn't set anymore once it's its turn. true if the registers changed
bool Stop_Wait(TalStop* stop, const u32* is_on);
u64  Code_AddFarJump(u64 near, const void* code, u32 size, u64* rets, u32* error); // near can be anywhere, it uses zeros in the same code
// watched memory can't be written while it's watched. call Close with what Open returned
u64  Watch_Open(u64 address);
void Watch_Close(u64 page);

bool FindMemory(u64 address, u64 size, MemoryInfo* out);
// code that can run but not be read, some games have only that. the plugin reads it, so this only works during a command
bool Code_IsHidden(u64 address, u64 size);
bool Code_Read(u64 address, void* out, u32 size);
bool Code_IsMainHidden();
