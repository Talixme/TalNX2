// what the plugin and the module in the game share
#pragma once
#include <switch.h>

static constexpr u64 TalMagic = 0x31483258'4E4C4154; // TALNX2H1
static constexpr u32 TalVersion = 3;
static constexpr u32 TalInputSize = 0x10000, TalOutputSize = 0x40000;
static constexpr int TalFreezeCount = 256, TalCaveCount = 128, TalTraceCount = 128;

enum TalOp : u32
{
    TalOp_Info = 1,  // -> main base, main size, trace slots, cave bytes left, result of the connection to kaihen
    TalOp_Query,     // address -> next address, count. output: TalRegion[]
    TalOp_Read,      // address, size -> bytes. pages that can't be read are zeros, rets[1] counts them
    TalOp_Write,     // address, size. input: the bytes. code is written by kaihen
    TalOp_Scan,      // start, end, type, low, high, regions (TalScan), step -> next, count, searched bytes. output: TalMatch[]
    TalOp_Gather,    // count, type. input: addresses. output: u64 values, and then a byte for each one, 1 if it was read
    TalOp_Pattern,   // start, end, length, regions -> next, count. input: bytes, masks. output: addresses
    TalOp_Pointers,  // start, end, count, largest offset, regions -> next, count. input: sorted targets. output: TalMatch[]
    TalOp_Freeze,    // slot. input: TalFreeze
    TalOp_Resolve,   // input: TalFreeze -> address, 0 if the chain is broken
    TalOp_CaveOn,    // id, hook, expected, words, relocations. input: words, TalReloc[] -> address of the cave
    TalOp_CaveOff,   // id
    TalOp_CaveSet,   // id, index of the word, value, size
    TalOp_TraceOn,   // id. input: TalTrace
    TalOp_TraceOff,  // id, or all with -1
    TalOp_TraceRead, // first id, count. output: TalRecord[]
    TalOp_Clear,     // stops all of the above
    TalOp_WatchOn,   // id, address, size, 1 for reads too, 1 to stop the thread
    TalOp_WatchOff,  // id, or all with -1
    TalOp_WatchRead, // id -> count. output: TalHit[]
    TalOp_StopRead,  // output: TalStop
    TalOp_Resume,    // 1 to take the registers, a thread that the others let stop first for a moment, or 0. input: TalStop
};

enum TalError : u32
{
    TalError_None,
    TalError_BadArgument,
    TalError_Unreadable,
    TalError_CodeWrite, // rets[0] is the result from kaihen
    TalError_Mismatch,  // rets[0] is what is there
    TalError_NoSpace,
    TalError_Exclusive, // between ldxr and stxr. a hook there would make the game hang
    TalError_CantMove,  // the instruction depends on where it is
    TalError_InUse,
    TalError_NotOn,
    TalError_CantWatch, // rets[0] is the result from the kernel. the memory is shared with the graphics chip or a service
    TalError_NoEntry,   // the start of the process doesn't look as expected
    // from the plugin
    TalError_NoGame = 100,
    TalError_NoAccess,
    TalError_NoHelper,
    TalError_OldHelper,
    TalError_Timeout, // the game is paused, or closed
    TalError_Lost,
    TalError_Failed,  // the payload says why
};

enum TalType : u32 { TalType_U8, TalType_U16, TalType_U32, TalType_U64, TalType_S8, TalType_S16, TalType_S32, TalType_S64, TalType_F32, TalType_F64, TalType_COUNT };
static constexpr u32 TalSizes[] = { 1, 2, 4, 8, 1, 2, 4, 8, 4, 8 };

enum TalScan : u32 { TalScan_Heap = 1, TalScan_Data = 2, TalScan_Code = 4, TalScan_Constants = 8 };

// the last one is the other way around, from the address to the source. for code that a game can only run, and not read
enum TalWrite : u32 { TalWrite_None, TalWrite_Wanted, TalWrite_Done, TalWrite_ReadWanted };

struct TalRegion { u64 Address, Size; u32 Type, Attributes, Permission, Reserved; };
struct TalMatch { u64 Address, Value; };

struct TalFreeze
{
    u64 Base;
    s32 Offsets[8]; // for each one, the pointer at the address is read and this is added
    u32 Depth, Type;
    u64 Value;
    u32 IsOn, Reserved;
};

enum TalRelocKind : u32
{
    // in 32-bit games the first and the last one are the address itself, behind ldr pc, [pc, #-4]. nothing is too far away for that
    TalReloc_Branch,   // b or bl to the target, an absolute address
    TalReloc_Original, // three words for the instruction that the hook replaced
    TalReloc_Return,   // b to behind the hook
};
struct TalReloc { u32 Index, Kind; u64 Target; };

struct TalTrace
{
    u64 Address;
    u64 WatchStart, WatchEnd; // only count it when it uses this memory. both 0 for always
    s64 Offset;               // the address it uses is base + offset + (index << shift)
    u8  Base, Index;          // registers. 31 is sp for the base, and none for the index. 255 if it uses no memory
    u8  Shift, Extend;        // 0 none, 1 uxtw, 2 sxtw
    u32 AccessSize;
    u64 Thread; // only this one, or 0 for all
    u32 Stops, Reserved;
};

static constexpr int TalUniqueCount = 12;
struct TalRecord
{
    TalTrace Trace;
    u32 IsOn, Lock;
    u32 Hits, Matched;
    u64 Uses[TalUniqueCount]; // different addresses that it used
    u32 UseHits[TalUniqueCount];
    u64 X[31], Sp, Flags; // the last time it matched. in 32-bit games these are r0 to r15
    u64 D[32];
};

static constexpr int TalWatchCount = 4, TalHitCount = 48, TalCallCount = 24;
// an instruction that used a watched address
struct TalHit
{
    u64 Pc, Address;
    u32 Count, Code;
    u64 X[31], Sp;
};

enum TalStopState : u32 { TalStop_None, TalStop_Stopped, TalStop_Resuming };
struct TalStop
{
    u32 State, Kind; // 0 for a trace, 1 for a watch
    u32 Id, Number;  // how many stops there were
    u64 Pc, Thread, Address;
    u64 X[31], Sp, Flags;
    u64 Q[32][2];
    u64 Calls[TalCallCount]; // return addresses
};

struct TalLink
{
    u64 Magic;
    u32 Version, Beat;
    u64 Input, Output;
    u32 ThreadError, CodeError;
    // from the plugin
    u32 Op, Reserved;
    u64 Args[8];
    u32 CommandId, Bits; // the first one is written after the rest. bits is 32 if the game has 32-bit code, and 0 for 64
    // from the module
    u64 Rets[8];
    u32 Error, DoneId;
    // started by nx2-flow's game loader, the module can't write code itself. the plugin does it for this
    u32 WriteState, WriteResult; // TalWrite
    u64 WriteAddress, WriteSource, WriteSize;
    // from nx2-flow. 0 if the console's own loader started the game
    u64 Main, Title;
};
