// runs once in any thread of the game, see inject.h. it is copied to where there are zeros behind some code, so
// it can't have data, or use anything of the c library
#include "../inject.h"
#include <kaihen.h>

// relative to the code, wherever that is
static const InjectArgs& GetArgs()
{
    const InjectArgs* args;
    asm("adr %0, g_Args" : "=r"(args));
    return *args;
}

extern "C" __attribute__((used)) void* memcpy(void* out, const void* in, size_t size)
{
    for (size_t i = 0; i < size; i++)
        ((volatile u8*)out)[i] = ((const u8*)in)[i];
    return out;
}

extern "C" __attribute__((used)) void* memset(void* out, int value, size_t size)
{
    for (size_t i = 0; i < size; i++)
        ((volatile u8*)out)[i] = value;
    return out;
}

// instead of svcSleepThread, which the plugin puts back afterwards
asm(R"(
    .pushsection .text.start, "ax"
    .global InjectStart
InjectStart:
    stp x29, x30, [sp, #-32]!
    str x0, [sp, #16]
    bl InjectWork
    ldr x0, [sp, #16]
    ldp x29, x30, [sp], #32
    svc #0xB
    ret
    .popsection
    .pushsection .text.zend, "ax"
    .balign 8
g_Args:
    .popsection
)");

static Result Svc_GetInfo(u64* out, u32 type)
{
    register u64 x0 asm("x0");
    register u64 x1 asm("x1") = type;
    register u64 x2 asm("x2") = CUR_PROCESS_HANDLE;
    register u64 x3 asm("x3") = 0;
    asm volatile("svc #0x29" : "=r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory", "cc");
    *out = x1;
    return x0;
}

static Result Svc_Query(MemoryInfo* out, u64 address)
{
    register u64 x0 asm("x0") = (u64)out;
    register u64 x1 asm("x1");
    register u64 x2 asm("x2") = address;
    asm volatile("svc #0x6" : "+r"(x0), "=r"(x1), "+r"(x2) : : "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory", "cc");
    return x0;
}

static Result Svc_SetHeapSize(u64* out, u64 size)
{
    register u64 x0 asm("x0");
    register u64 x1 asm("x1") = size;
    asm volatile("svc #0x1" : "=r"(x0), "+r"(x1) : : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory", "cc");
    *out = x1;
    return x0;
}

extern "C" Result InjectSend(Handle session);
asm(R"(
    .pushsection .text.InjectSend, "ax"
InjectSend:
    svc #0x21
    ret
    .popsection
)");

// two megabytes more at the end of the heap. the game doesn't know about them
static Result GetMemory(u64* out)
{
    u64 start, size, at;
    Result rc = Svc_GetInfo(&start, InfoType_HeapRegionAddress);
    if (R_SUCCEEDED(rc))
        rc = Svc_GetInfo(&size, InfoType_HeapRegionSize);
    if (R_FAILED(rc))
        return rc;
    MemoryInfo info;
    u64 end = start;
    while (end < start + size)
    {
        rc = Svc_Query(&info, end);
        if (R_FAILED(rc))
            return rc;
        if (info.type == MemType_Unmapped || info.addr + info.size <= end)
            break;
        end = info.addr + info.size;
    }
    end = (end + 0x1FFFFF) & ~0x1FFFFFull;
    rc = Svc_SetHeapSize(&at, end - start + 0x200000);
    *out = end;
    return rc;
}

static Result Map(const InjectArgs& args, Handle session, u64 source)
{
    const KaihenJitImageRange ranges[] =
    {
        { .offset = 0x1000, .size = args.Constants - 0x1000u, .permission = Perm_Rx },
        { .offset = args.Constants, .size = args.Data - args.Constants, .permission = Perm_R },
        { .offset = args.Data, .size = args.End - args.Data, .permission = Perm_Rw },
    };
    const struct { u64 Pid, Destination, Source, Size, Count; } in = { 0, args.Target, source, args.End, 3 };
    Service ro = {};
    ro.session = session;
    void* const base = armGetTls();
    const SfBuffer buffers[] = { { ranges, sizeof(ranges) } };
    void* const data = serviceMakeRequest(&ro, KaihenRoCommand_MapJitImage, 0, sizeof(in), true,
        { SfBufferAttr_HipcMapAlias | SfBufferAttr_In }, buffers, 0, nullptr, 0, nullptr);
    memcpy(data, &in, sizeof(in));
    Result rc = InjectSend(session);
    if (R_FAILED(rc))
        return rc;
    const HipcResponse response = hipcParseResponse(base);
    const CmifOutHeader* const header = (const CmifOutHeader*)cmifGetAlignedDataStart(response.data_words, base);
    return header->magic == CMIF_OUT_HEADER_MAGIC ? header->result : MAKERESULT(Module_Libnx, LibnxError_InvalidCmifOutHeader);
}

extern "C" __attribute__((used)) void InjectWork()
{
    const InjectArgs& args = GetArgs();
    u64* const state = (u64*)args.State;
    u64* const result = (u64*)args.Result;
    u64 now = Inject_WantsMemory;
    if (__atomic_compare_exchange_n(state, &now, (u64)Inject_GetsMemory, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    {
        u64 source, step = InjectStep_Heap;
        Result rc = GetMemory(&source);
        if (R_SUCCEEDED(rc))
        {
            step = InjectStep_Map;
            rc = MAKERESULT(Module_Libnx, LibnxError_NotFound);
            for (int i = 0; i < InjectHandles && R_FAILED(rc) && args.Handles[i] != 0; i++)
                rc = Map(args, args.Handles[i], source);
        }
        *result = step << 32 | rc;
        __atomic_store_n(state, (u64)(R_SUCCEEDED(rc) ? Inject_HasMemory : Inject_Failed), __ATOMIC_RELEASE);
        return;
    }
    now = Inject_WantsStart;
    if (__atomic_compare_exchange_n(state, &now, (u64)Inject_Starts, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    {
        const u32 rc = ((int (*)(const void*))(args.Target + args.Entry))(nullptr);
        *result = (u64)InjectStep_Start << 32 | rc;
        __atomic_store_n(state, (u64)(rc == 0 ? Inject_Started : Inject_Failed), __ATOMIC_RELEASE);
    }
}
