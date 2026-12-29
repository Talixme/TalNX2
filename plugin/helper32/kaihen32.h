#pragma once
#include <switch.h>

static constexpr u32 CodeWriteMax = 0x1000; // of one entry
struct CodeWrite { u64 Address; u32 Size, Flags; };
// the ro service of kaihen writes into code, a game can't do it itself
Result Kaihen_WriteCode(Service* ro, const CodeWrite* writes, u32 count, const void* data, u32 size);
