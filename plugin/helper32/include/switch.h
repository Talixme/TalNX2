// the small part of the switch's kernel that the helper needs, for 32-bit games. there is no library for those
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;
typedef u32      Result;
typedef u32      Handle;

#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)

static constexpr Handle CUR_PROCESS_HANDLE = 0xFFFF8001;
enum { Perm_R = 1, Perm_W = 2, Perm_X = 4, Perm_Rw = 3, Perm_Rx = 5 };
enum { MemAttr_IsUncached = 8 };
enum
{
    MemType_Unmapped = 0, MemType_Io = 1, MemType_CodeStatic = 3, MemType_CodeMutable = 4, MemType_Heap = 5,
    MemType_ModuleCodeStatic = 8, MemType_ModuleCodeMutable = 9,
};

struct MemoryInfo { u64 addr, size; u32 type, attr, perm, ipc_refcount, device_refcount, padding; };
struct Service { Handle session; };

Result svcQueryMemory(MemoryInfo* info, u32* page, u64 address);
void   svcSleepThread(s64 ns);
u64    armGetSystemTick();
u64    armTicksToNs(u64 ticks);
