// as much of a console as the plugin and the module need, for tests on linux
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef u32 Result; typedef u32 Handle;
#define R_SUCCEEDED(r) ((r) == 0)
#define R_FAILED(r) ((r) != 0)
#define MAKERESULT(m, d) (((m) & 0x1FF) | ((d) << 9))
#define BIT(n) (1u << (n))
#define NX_INLINE static inline
enum { Module_Libnx = 345, LibnxError_NotFound = 1, LibnxError_OutOfMemory = 2 };
enum { Perm_None = 0, Perm_R = 1, Perm_W = 2, Perm_X = 4, Perm_Rw = 3, Perm_Rx = 5 };
enum { MemType_Unmapped = 0, MemType_Io = 1, MemType_CodeStatic = 3, MemType_CodeMutable = 4, MemType_Heap = 5, MemType_ModuleCodeStatic = 8, MemType_ModuleCodeMutable = 9, MemType_Reserved = 16 };
enum { MemAttr_IsUncached = 8 };
struct MemoryInfo { u64 addr, size; u32 type, attr, perm, ipc_refcount, device_refcount, padding; };
struct Service { Handle session; };
Result svcQueryMemory(MemoryInfo* info, u32* page, u64 address);
enum { InfoType_HeapRegionAddress = 4, InfoType_HeapRegionSize = 5, InfoType_AliasRegionAddress = 2, InfoType_AliasRegionSize = 3, InfoType_StackRegionAddress = 14, InfoType_StackRegionSize = 15, InfoType_ProgramId = 18 };
Result svcGetInfo(u64* out, u32 id, Handle process, u64 sub);
static inline Result svcCloseHandle(Handle) { return 0; }
static inline Result svcGetProcessId(u64* out, Handle) { *out = 1; return 0; }
#define CUR_PROCESS_HANDLE 0xFFFF8001
static inline void serviceClose(Service*) {}
u8* armGetTls();
Result svcSetMemoryPermission(void* address, u64 size, u32 perm);
static inline void svcSleepThread(s64 ns) { timespec t = { ns / 1000000000, ns % 1000000000 }; nanosleep(&t, nullptr); }
static inline u64 armGetSystemTick() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static inline u64 armTicksToNs(u64 t) { return t; }
struct Mutex { pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; };
static inline void mutexLock(Mutex* m) { pthread_mutex_lock(&m->m); }
static inline void mutexUnlock(Mutex* m) { pthread_mutex_unlock(&m->m); }
static inline Result pmdmntInitialize() { return 0; }
static inline void pmdmntExit() {}
inline Result pmdmntGetProgramId(u64* out, u64) { *out = 0; return 1; }
Result pmdmntGetApplicationProcessId(u64* pid);
static inline Result fsdevCommitDevice(const char*) { return 0; }
struct Thread { pthread_t t; void (*f)(void*); };
static inline Result threadCreate(Thread* t, void (*f)(void*), void*, void*, size_t, int, int) { t->f = f; return 0; }
static inline Result threadStart(Thread* t) { return pthread_create(&t->t, nullptr, (void* (*)(void*))t->f, nullptr); }
enum { BsdServiceType_Auto = 0 };
struct SocketInitConfig { u32 tcp_tx_buf_size, tcp_rx_buf_size, tcp_tx_buf_max_size, tcp_rx_buf_max_size, sb_efficiency, num_bsd_sessions, bsd_service_type; };
static inline Result socketInitialize(const SocketInitConfig*) { return 0; }
static inline void socketExit() {}
static inline Result threadWaitForExit(Thread* t) { return pthread_join(t->t, nullptr); }
static inline Result threadClose(Thread*) { return 0; }
static inline Result sslInitialize(u32) { return 0; }
static inline void sslExit() {}
