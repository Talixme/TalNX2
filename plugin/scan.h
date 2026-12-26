// searches with several steps, that run and stay on the console. the pc only gets how many are left, and the first ones
#pragma once
#include "tal_link.h"
#include <string>

enum ScanCompare : u32
{
    Scan_InRange, // low <= value <= high
    Scan_Changed,
    Scan_Unchanged,
    Scan_Increased,
    Scan_Decreased,
    Scan_ChangedBy, // low is the difference, as an s64, or as a double for floats
    Scan_All,       // keeps all of them, and only has the new values
    Scan_CompareCount,
};

struct ScanRange { u64 Start, End; };

struct ScanState
{
    u64  Done, Total, Count; // done and total are only for the progress. the results so far, and then all of them
    bool IsRunning, IsUnknown, CanUndo, CanRedo;
};

// these begin a search, and Scan_Work runs a part of it. they return what is wrong, or nothing
std::string Scan_Start(u32 type, u64 low, u64 high, u32 step, u32 kinds, const ScanRange* ranges, u32 count);
// remembers all values. only_low leaves out 0 and large ones in the next search
std::string Scan_StartUnknown(u32 type, bool only_low, const ScanRange* ranges, u32 count);
std::string Scan_Next(u32 compare, u64 low, u64 high, bool is_not, bool from_first);
std::string Scan_Work(u32 milliseconds);
std::string Scan_Go(bool redo);
void        Scan_Cancel(); // the results before it are there again
void        Scan_End();
ScanState   Scan_GetState();
// the first ones, as addresses and values
std::string Scan_Read(TalMatch* out, u32 max, u32* count);
