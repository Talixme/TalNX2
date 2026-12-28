#include "remote.h"
#include "engine.h"
#include <malloc.h>
#include <stdio.h>
#include <string.h>

static constexpr u64 WaitNs = 9000000000;

static std::string Fail(const char* what, Result rc)
{
    char text[96];
    snprintf(text, sizeof(text), "%s: 0x%x", what, rc);
    return text;
}

// ---- a service that doesn't answer may only stop this thread, and not the server

enum JobKind { Job_None, Job_Screenshot, Job_Press, Job_RemovePad, Job_GetName, Job_CloseGame };
static Mutex g_Lock;
static struct
{
    bool        HasThread, IsBusy;
    JobKind     Kind;
    PadInput    Input;
    u64         Title;
    std::string Error, Name;
    u32         Size;
} g_Job;
static Thread g_Thread;
static u8     g_Picture[CAPSSC_JPEG_BUFFER_SIZE] __attribute__((aligned(0x1000)));

static std::string TakeScreenshot(u32* size)
{
    Result rc = capsscInitialize();
    if (R_FAILED(rc))
        return Fail("The console doesn't let plugins take pictures", rc);
    u64 written = 0;
    // the first one is what screenshots of the user show
    std::string errors;
    for (const ViLayerStack stack : { ViLayerStack_Screenshot, ViLayerStack_Default, ViLayerStack_LastFrame, ViLayerStack_ApplicationForDebug, ViLayerStack_Lcd, ViLayerStack_Recording })
    {
        rc = capsscCaptureJpegScreenShot(&written, g_Picture, sizeof(g_Picture), stack, 1000000000);
        if (R_SUCCEEDED(rc) && written != 0)
            break;
        char text[32];
        snprintf(text, sizeof(text), " %d:0x%x", (int)stack, rc);
        errors += text;
    }
    capsscExit();
    if (R_SUCCEEDED(rc) && written == 0)
        return "Can't take a picture of this screen," + errors;
    if (R_FAILED(rc))
        return "This game doesn't let the console take pictures," + errors;
    if (R_FAILED(rc) || written == 0 || written > sizeof(g_Picture))
        return Fail("Can't take a picture of this screen", rc);
    *size = written;
    return "";
}

static struct
{
    bool                IsOpen;
    void*               Memory;
    HiddbgHdlsSessionId Session;
    HiddbgHdlsHandle    Handle;
} g_Pad;

static std::string RemovePad()
{
    if (!g_Pad.IsOpen)
        return "";
    hiddbgDetachHdlsVirtualDevice(g_Pad.Handle);
    hiddbgReleaseHdlsWorkBuffer(g_Pad.Session);
    hiddbgExit();
    free(g_Pad.Memory);
    g_Pad = {};
    return "";
}

static std::string AddPad()
{
    bool is_there = false;
    if (g_Pad.IsOpen && R_SUCCEEDED(hiddbgIsHdlsVirtualDeviceAttached(g_Pad.Session, g_Pad.Handle, &is_there)) && is_there)
        return "";
    RemovePad();
    Result rc = hiddbgInitialize();
    if (R_FAILED(rc))
        return Fail("The console doesn't let plugins add a controller", rc);
    static constexpr size_t size = 0x1000;
    g_Pad.Memory = memalign(0x1000, size);
    if (g_Pad.Memory == nullptr)
    {
        hiddbgExit();
        return "No memory for a controller";
    }
    memset(g_Pad.Memory, 0, size);
    rc = hiddbgAttachHdlsWorkBuffer(&g_Pad.Session, g_Pad.Memory, size);
    if (R_SUCCEEDED(rc))
    {
        HiddbgHdlsDeviceInfo info = {};
        info.deviceType = HidDeviceType_FullKey3;
        info.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
        info.singleColorBody = info.colorLeftGrip = info.colorRightGrip = 0xFF2D2D2D;
        info.singleColorButtons = 0xFFE6E6E6;
        rc = hiddbgAttachHdlsVirtualDevice(&g_Pad.Handle, &info);
        if (R_FAILED(rc))
            hiddbgReleaseHdlsWorkBuffer(g_Pad.Session);
    }
    if (R_FAILED(rc))
    {
        hiddbgExit();
        free(g_Pad.Memory);
        g_Pad = {};
        return Fail("Can't add a controller", rc);
    }
    g_Pad.IsOpen = true;
    svcSleepThread(1500000000); // until the game has seen it
    return "";
}

static std::string Press(const PadInput& input)
{
    if (const std::string error = AddPad(); !error.empty())
        return error;
    HiddbgHdlsState state = {};
    state.battery_level = 4;
    state.buttons = input.Buttons;
    state.analog_stick_l = { input.LeftX, input.LeftY };
    state.analog_stick_r = { input.RightX, input.RightY };
    Result rc = hiddbgSetHdlsState(g_Pad.Handle, &state);
    if (R_SUCCEEDED(rc))
        svcSleepThread(input.HoldMs * 1000000ll);
    state.buttons = 0;
    state.analog_stick_l = state.analog_stick_r = {};
    // a button that stays down would be worse than any error
    const Result released = hiddbgSetHdlsState(g_Pad.Handle, &state);
    if (R_FAILED(released))
        RemovePad();
    return R_FAILED(rc) ? Fail("Can't press that", rc) : R_FAILED(released) ? Fail("Can't let go of the buttons, the controller was removed", released) : "";
}

static std::string GetName(u64 title, std::string* name)
{
    Result rc = nsInitialize();
    if (R_FAILED(rc))
        return Fail("Can't ask for the name", rc);
    static NsApplicationControlData data;
    u64 size = 0;
    rc = nsGetApplicationControlData2(NsApplicationControlSource_Storage, title, &data, sizeof(data), 0, 0, &size, nullptr);
    if (R_FAILED(rc))
        rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, title, &data, sizeof(data), &size);
    nsExit();
    if (R_FAILED(rc) || size < sizeof(data.nacp))
        return Fail("The console doesn't know this title", rc);
    // for the console's language, some titles have them compressed
    NacpLanguageEntry* entry = nullptr;
    if (R_SUCCEEDED(nacpGetLanguageEntry(&data.nacp, &entry)) && entry != nullptr && entry->name[0] != 0)
    {
        name->assign(entry->name, strnlen(entry->name, sizeof(entry->name)));
        return "";
    }
    return "This title has no name";
}

static std::string CloseGame(u64 pid)
{
    if (pid == 0 || Engine_GetPid() != pid)
        return "This game isn't open anymore";
    Result rc = pmshellInitialize();
    if (R_FAILED(rc))
        return Fail("The console doesn't let plugins close a game", rc);
    rc = pmshellTerminateProcess(pid);
    pmshellExit();
    if (R_FAILED(rc))
        return Fail("Can't close the game", rc);
    for (int i = 0; i < 50; i++)
    {
        if (Engine_GetPid() != pid)
            return "";
        svcSleepThread(100000000);
    }
    return "The console was asked to close the game, but it's still open";
}

static void WorkThread(void*)
{
    while (true)
    {
        mutexLock(&g_Lock);
        const JobKind kind = g_Job.IsBusy ? g_Job.Kind : Job_None;
        const PadInput input = g_Job.Input;
        const u64 title = g_Job.Title;
        mutexUnlock(&g_Lock);
        if (kind == Job_None)
        {
            svcSleepThread(10000000);
            continue;
        }
        u32 size = 0;
        std::string name;
        const std::string error = kind == Job_GetName ? GetName(title, &name) : kind == Job_Screenshot ? TakeScreenshot(&size) : kind == Job_Press ? Press(input) : kind == Job_CloseGame ? CloseGame(title) : RemovePad();
        mutexLock(&g_Lock);
        g_Job.Error = error;
        g_Job.Name = name;
        g_Job.Size = size;
        g_Job.IsBusy = false;
        mutexUnlock(&g_Lock);
    }
}

// only the server's thread calls this
static std::string Run(JobKind kind, const PadInput& input, u32* size, u64 title = 0, std::string* name = nullptr)
{
    mutexLock(&g_Lock);
    if (!g_Job.HasThread)
        g_Job.HasThread = R_SUCCEEDED(threadCreate(&g_Thread, WorkThread, nullptr, nullptr, 0x8000, 0x2C, -2)) && R_SUCCEEDED(threadStart(&g_Thread));
    const bool can_start = g_Job.HasThread && !g_Job.IsBusy;
    if (can_start)
    {
        g_Job.Kind = kind;
        g_Job.Input = input;
        g_Job.Title = title;
        g_Job.IsBusy = true;
    }
    mutexUnlock(&g_Lock);
    if (!can_start)
        return "The console is still busy with the last picture or button";
    for (u64 waited = 0; waited < WaitNs; waited += 10000000)
    {
        svcSleepThread(10000000);
        mutexLock(&g_Lock);
        const bool is_done = !g_Job.IsBusy;
        const std::string error = is_done ? g_Job.Error : "";
        if (is_done && size != nullptr)
            *size = g_Job.Size;
        if (is_done && name != nullptr)
            *name = g_Job.Name;
        mutexUnlock(&g_Lock);
        if (is_done)
            return error;
    }
    return "The console doesn't answer to that";
}

std::string Remote_TakeScreenshot(void* out, u32 max_size, u32* size)
{
    *size = 0;
    const std::string error = Run(Job_Screenshot, {}, size);
    if (!error.empty())
        return error;
    if (*size > max_size)
        return "The picture is too large";
    memcpy(out, g_Picture, *size);
    return "";
}

std::string Remote_Press(const PadInput& input) { return Run(Job_Press, input, nullptr); }
std::string Remote_RemovePad() { return Run(Job_RemovePad, {}, nullptr); }
std::string Remote_GetName(u64 title, std::string* name) { return Run(Job_GetName, {}, nullptr, title, name); }
std::string Remote_CloseGame(u64 pid) { return Run(Job_CloseGame, {}, nullptr, pid); }

u32 Remote_ListProcesses(u64* out, u32 most)
{
    if (R_FAILED(pmdmntInitialize()))
        return 0;
    u32 count = 0;
    // they are numbered from 1 since the console started
    for (u64 pid = 1; pid < 1024 && count < most; pid++)
        if (u64 title = 0; R_SUCCEEDED(pmdmntGetProgramId(&title, pid)))
        {
            out[count * 2] = pid;
            out[count * 2 + 1] = title;
            count++;
        }
    pmdmntExit();
    return count;
}
