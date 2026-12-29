#pragma once
#include <switch.h>
#define KAIHEN_CODE_WRITE_MAX_RANGE_SIZE 0x1000
struct KaihenCodeWrite { u64 address; u32 size, flags; };
Result kaihenWriteCode(Service*, const KaihenCodeWrite* writes, size_t count, const void* payload, size_t payload_size, u32* written);
static inline Result kaihenOpenProcessMemoryService(Service*) { return 0; }
static inline Result kaihenGetApplicationProcess(Service*, u64, Handle* out) { *out = 1; return 0; }
Result kaihenQueryApplicationMemory(Service*, Handle, u64 address, MemoryInfo* out);
Result kaihenReadApplicationMemory(Service*, Handle, u64 address, void* out, size_t size);
Result kaihenWriteApplicationMemory(Service*, Handle, u64 address, const void* data, size_t size);
struct KaihenJitImageRange { u64 offset, size; u32 permission, reserved; };
