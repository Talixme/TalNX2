// runs the hooks of the 32-bit helper on simulated arm code, with a pretended kernel and kaihen. see arm32.sh
#include "../../helper/ops.h"
#include <string.h>
extern "C" void HelperInit();
static int Linux(int number, int a = 0, int b = 0, int c = 0, int d = 0, int e = 0, int f = 0)
{
    register int r0 asm("r0") = a, r1 asm("r1") = b, r2 asm("r2") = c, r3 asm("r3") = d, r4 asm("r4") = e, r5 asm("r5") = f, r7 asm("r7") = number;
    asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}
static void Print(const char* text) { u32 n = 0; while (text[n]) n++; Linux(4, 1, (int)text, n); }
static void PrintHex(u32 v) { char t[10] = "00000000 "; for (int i = 0; i < 8; i++) t[i] = "0123456789ABCDEF"[v >> (28 - i * 4) & 15]; Print(t); }
static int g_Failed;
static void Check(bool ok, const char* what) { Print(ok ? "ok   " : "FAIL "); Print(what); Print("\n"); g_Failed += !ok; }

extern "C" u8 g_Space[];
extern u8 __executable_start, _etext;
struct Fake { u32 Start, Size, Type, Perm; };
static Fake g_Map[8]; static int g_MapCount;
alignas(8) static u32 g_Tls[64];
static u64 g_Tick = 1000000; static int g_Threads, g_Attached; static bool g_Narrow;
static TalLink* g_LinkSeen;
extern "C"
{
    u32* GetTls() { return g_Tls; }
    u32 SvcQueryMemory(void* info, u32, u32 address)
    {
        u32 start = 0, end = 0;
        Fake now = {};
        for (int i = 0; i < g_MapCount; i++)
        {
            const Fake& m = g_Map[i];
            if (address >= m.Start && address - m.Start < m.Size) { now = m; break; }
            if (m.Start + m.Size <= address && m.Start + m.Size > start) start = m.Start + m.Size;
            if (m.Start > address && (end == 0 || m.Start < end)) end = m.Start;
        }
        if (now.Size == 0) now = { start, end - start, 0, 0 };
        u32* w = (u32*)info;
        if (g_Narrow) { w[0] = now.Start; w[1] = now.Size; w[2] = now.Type; w[3] = 0; w[4] = now.Perm; }
        else { w[0] = now.Start; w[1] = 0; w[2] = now.Size; w[3] = end == 0 && now.Type == 0 ? 1 : 0; w[4] = now.Type; w[5] = 0; w[6] = now.Perm; }
        return 0;
    }
    u32 SvcCreateThread(s32 priority, void (*)(void*), void*, void* stack, s32 core, Handle* out) { g_Threads += priority == 59 && core == 2 && stack != nullptr; *out = 7; return 0; }
    u32 SvcStartThread(Handle t) { g_Threads += t == 7; return 0; }
    void SvcSleepThread(u32 low, u32) { g_Tick += low / 52; }
    u32 SvcSetThreadCoreMask(Handle, s32, u32, u32) { return 0; }
    u32 SvcCloseHandle(Handle) { return 0; }
    u64 SvcGetSystemTick() { return g_Tick += 10; }
    u32 SvcGetInfo(u32, u32 id, Handle, u32, u64* out) { *out = id == 0 ? 7 : 1ull << 59 | 1ull << 44; return 0; }
    // like kaihen's ro reads it
    u32 SvcSendSyncRequest(Handle session)
    {
        if (session != 0x55 || (g_Tls[0] & 0xFFFF) != 4 || g_Tls[1] >> 31 != 1 || (g_Tls[2] & 1) != 1) return 1;
        const u32 copies = g_Tls[2] >> 1 & 15, buffers = g_Tls[0] >> 20 & 15;
        u32 at = 5 + copies;
        const u32* buffer = &g_Tls[at];
        at = (at + buffers * 3 + 3) & ~3u;
        if (g_Tls[at] != 0x49434653) return 2;
        const u32 command = g_Tls[at + 2];
        u32 result = 3; u64 value = 0;
        if (command == 65019) { g_Attached += copies == 1 && g_Tls[5] == 0xFFFF8001 && buffers == 0; result = 0; }
        if (command == 65018 && buffers == 2)
        {
            u64 count; memcpy(&count, &g_Tls[at + 6], 8);
            struct W { u64 Address; u32 Size, Flags; };
            const W* writes = (const W*)buffer[1]; const u8* data = (const u8*)buffer[4]; u32 done = 0;
            result = buffer[0] == count * 16 ? 0 : 4;
            for (u32 i = 0; i < count && result == 0; i++) { if (writes[i].Size > 0x1000) result = 5; else memcpy((void*)(u32)writes[i].Address, data + done, writes[i].Size); done += writes[i].Size; }
            if (done != buffer[3]) result = 6;
            value = count;
            Linux(0x0F0002, writes[0].Address, writes[0].Address + writes[0].Size, 0);
        }
        memset(g_Tls, 0, sizeof(g_Tls));
        g_Tls[1] = 8; g_Tls[4] = 0x4F434653; g_Tls[6] = result; memcpy(&g_Tls[8], &value, 8);
        return 0;
    }
    Result FakeInit() asm("_ZN2nn2sm10InitializeEv"); Result FakeInit() { return 0; }
    void FakeExit() asm("_ZN2nn2sm8FinalizeEv"); void FakeExit() {}
    Result FakeGet(Handle* out, const char*, u32) asm("_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcj"); Result FakeGet(Handle* out, const char* name, u32 n) { *out = n == 6 && name[0] == 'l' ? 0x55 : 0; return 0; }
}

// a function of the "game". each instruction of it gets a hook, and the result has to stay the same
asm(R"(
    .syntax unified
    .arm
    .fpu neon
    .section .rodata.game, "a"
    .balign 4
    .global GameStart
GameStart:
    push {r4-r11, lr}
    ldr r4, 5f
    adr r5, 5f
    adr r6, GameStart
    movw r7, #0xF123
    movt r7, #0x4567
    add r4, r4, r0
    ldr r8, [r5, #4]
    subs r9, r0, #3
    bgt 1f
    add r4, r4, #100
1:  ldrne r10, [r5]
    moveq r10, #9
    bl GameCallee
    adr r12, GameCallee
    blx r12
    clz r11, r0
    ubfx r11, r7, #3, #16
    sxtb r6, r7
    cmp r9, #5
    addlt r4, r4, r11
    bfc r7, #0, #4
    mul r9, r4, r7
    eor r4, r4, r9
    eor r4, r4, r8
    eor r4, r4, r10
    eor r4, r4, r6
    vmov s0, r4
    vcvt.f32.s32 s0, s0
    vldr s1, [r5]
    vadd.f32 s0, s0, s1
    vmov r3, s0
    eor r0, r4, r3
    eor r0, r0, r11
    b 3f
    mov r0, #0
3:  mov r1, r0
    pop {r4-r11, pc}
5:  .word 0x12345678, 0x9ABCDEF0
GameCallee:
    add r4, r4, #7
    eor r0, r0, r4
    bx lr
    .global GameEnd
GameEnd:
    .text
)");
extern "C" const u32 GameStart[], GameEnd[];
alignas(8) static u8 g_Output2[64];

static bool Near(u32 main_at, const char* what)
{
    const u32 count = GameEnd - GameStart;
    g_Map[1].Start = main_at;
    u32* game = (u32*)(main_at + 0x100);
    memset((void*)main_at, 0, 0x2000);
    for (u32 i = 0; i < 0x1800 / 4; i++) ((u32*)main_at)[i] = 0xE1A00000;
    memcpy(game, GameStart, count * 4);
    u32 (*const run)(u32) = (u32 (*)(u32))game;
    u32 expected[8]; for (u32 i = 0; i < 8; i++) expected[i] = run(i);
    u32 cave_ok = 0, trace_ok = 0, moved = 0, wrong = 0;
    static u32 input[16];
    for (u32 i = 0; i < count; i++)
    {
        const bool is_data = &GameStart[i] >= GameEnd - 5 && &GameStart[i] < GameEnd - 3;
        if (is_data) continue;
        const u32 at = (u32)&game[i], before = game[i];
        u64 rets[8] = {};
        // cave: nothing but the original
        input[0] = input[1] = input[2] = 0xE1A00000; input[3] = 0xE51FF004; input[4] = 0;
        const TalReloc relocs[] = { { 0, TalReloc_Original, 0 }, { 4, TalReloc_Return, 0 } };
        memcpy(&input[5 + 1], relocs, sizeof(relocs));
        static u8 raw[64]; memcpy(raw, input, 20); memcpy(raw + 20, relocs, sizeof(relocs));
        const u64 args[8] = { i, at, before, 5, 2 };
        u32 error = Cave_On(args, raw, rets);
        if (error == TalError_CantMove) { PrintHex(before); Print("can't move\n"); continue; }
        moved++;
        if (error != 0) { PrintHex(error); PrintHex(at); Print("cave error\n"); wrong++; continue; }
        bool ok = game[i] != before;
        for (u32 v = 0; v < 8; v++) ok = ok && run(v) == expected[v];
        ok = Cave_Off(i, rets) == 0 && game[i] == before && ok;
        cave_ok += ok; if (!ok) { PrintHex(before); Print("cave changes the result\n"); }
        TalTrace trace = {}; trace.Address = at; trace.Base = 255;
        error = Trace_On(i % 128, trace, rets);
        ok = error == 0;
        for (u32 v = 0; v < 8 && ok; v++) ok = run(v) == expected[v];
        ok = Trace_Off(i % 128, rets) == 0 && game[i] == before && ok;
        trace_ok += ok; if (!ok) { PrintHex(before); PrintHex(error); Print("trace changes the result\n"); }
    }
    PrintHex(moved); PrintHex(cave_ok); PrintHex(trace_ok); PrintHex(count);
    Check(moved > 40 && cave_ok == moved && trace_ok == moved && wrong == 0, what);
    return true;
}

extern "C" void Test()
{
    // the "game" is somewhere else, the module is this program
    const u32 self = (u32)g_Space & ~0xFFFu;
    Linux(125, self, 0x11000, 7);
    const u32 close = Linux(192, 0x1000000, 0x2000, 7, 0x32, -1, 0), far = Linux(192, 0x20000000, 0x2000, 7, 0x32, -1, 0), heap = Linux(192, 0x30000000, 0x10000, 3, 0x32, -1, 0);
    g_Map[0] = { 0x8000, 0x1000, MemType_CodeStatic, Perm_Rx };
    g_Map[1] = { close, 0x2000, MemType_CodeStatic, Perm_Rx };
    g_Map[2] = { heap, 0x10000, MemType_Heap, Perm_Rw };
    g_Map[3] = { (u32)g_Input & ~0xFFFu, 0x1000, MemType_CodeMutable, Perm_Rw };
    g_MapCount = 4;
    HelperInit();
    Check(g_Attached == 1 && g_Threads == 2, "attaches to kaihen and starts its thread");
    Near(close, "hooks next to the module");
    // registers in a trace
    u64 rets[8] = {}; u32* game = (u32*)(close + 0x100);
    TalTrace trace = {}; trace.Address = (u32)&game[7]; trace.Base = 5; trace.Offset = 4; trace.Index = 255; trace.AccessSize = 4;
    Check(Trace_On(0, trace, rets) == 0, "trace"); ((u32 (*)(u32))game)(6);
    TalRecord record; Trace_Copy(0, 1, (u8*)&record); Trace_Off(0, rets);
    Check(record.Hits == 1 && record.X[0] == 6 && record.X[7] == 0x4567F123 && record.X[15] == trace.Address + 8 && record.Uses[0] == record.X[5] + 4 && record.X[4] == 0x12345678 + 6, "the registers");
    // scans, pointers
    u32* const h = (u32*)heap; h[10] = 1234; h[20] = (u32)&h[10] - 8; float f = 2.5f; memcpy(&h[30], &f, 4);
    TalLink link = {}; link.Op = TalOp_Scan; link.Args[0] = 0; link.Args[1] = ~0ull; link.Args[2] = TalType_S32; link.Args[3] = link.Args[4] = 1234; link.Args[5] = TalScan_Heap; link.Args[6] = 4; Ops_Run(&link);
    Check(link.Error == 0 && link.Rets[1] == 1 && ((TalMatch*)g_Output)->Address == (u32)&h[10], "finds a number");
    float low = 2, high = 3; link.Args[0] = 0; link.Args[2] = TalType_F32; link.Args[3] = link.Args[4] = 0; memcpy(&link.Args[3], &low, 4); memcpy(&link.Args[4], &high, 4); Ops_Run(&link);
    Check(link.Error == 0 && link.Rets[1] == 1 && ((TalMatch*)g_Output)->Address == (u32)&h[30], "finds a float");
    u64 target = (u32)&h[10]; memcpy(g_Input, &target, 8); link.Op = TalOp_Pointers; link.Args[0] = 0; link.Args[2] = 1; link.Args[3] = 0x100; link.Args[4] = TalScan_Heap; Ops_Run(&link);
    Check(link.Error == 0 && link.Rets[1] == 1 && ((TalMatch*)g_Output)->Address == (u32)&h[20], "finds a pointer");
    TalFreeze freeze = {}; freeze.Base = (u32)&h[20]; freeze.Depth = 1; freeze.Offsets[0] = 8; freeze.Type = TalType_S32; freeze.Value = 99; freeze.IsOn = 1; memcpy(g_Input, &freeze, sizeof(freeze)); link.Op = TalOp_Freeze; link.Args[0] = 0; Ops_Run(&link); Ops_Freeze();
    Check(h[10] == 99, "freezes through a pointer");
    link.Op = TalOp_Query; link.Args[0] = 0; Ops_Run(&link); Check(link.Error == 0 && link.Rets[1] == 4 && link.Rets[0] == 0, "lists the memory");
    g_Narrow = true; Ops_Run(&link); Check(link.Error == 0 && link.Rets[1] == 4, "lists the memory if the kernel gives 32-bit sizes"); g_Narrow = false;
    Print(g_Failed == 0 ? "ALL OK\n" : "FAILED\n");
    Linux(1, g_Failed != 0);
}
asm(".global _start\n_start:\n mov r11, #0\n bl Test\n");
