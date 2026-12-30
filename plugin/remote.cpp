#include "remote.h"
#include "engine.h"
#include <dirent.h>
#include <malloc.h>
#include <nx2-imgui/overlay.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static constexpr u64 WaitNs = 9000000000;

static std::string Fail(const char* what, Result rc)
{
    char text[96];
    snprintf(text, sizeof(text), "%s: 0x%x", what, rc);
    return text;
}

// ---- a service that doesn't answer may only stop this thread, and not the server

enum JobKind { Job_None, Job_Screenshot, Job_Press, Job_RemovePad, Job_GetName, Job_CloseGame, Job_ListPads };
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
static std::string g_Picture; // the file of the last one, until all of it is on the pc
static u64    g_PictureSize;

static constexpr char Album[] = "sdmc:/Nintendo/Album";

// the last name in a folder, by its order. pictures and their folders are called by date and time
static std::string FindLast(const std::string& folder)
{
    std::string last;
    if (DIR* dir = opendir(folder.c_str()))
    {
        while (const dirent* entry = readdir(dir))
            if (entry->d_name[0] != '.' && last < entry->d_name)
                last = entry->d_name;
        closedir(dir);
    }
    return last;
}

static std::string FindLastPicture()
{
    std::string path = Album;
    for (int i = 0; i < 4; i++) // year, month, day, file
    {
        const std::string name = FindLast(path);
        if (name.empty())
            return "";
        path += '/' + name;
    }
    return path;
}

static Result SetCaptureButton(bool down)
{
    // not in libounce, but they are next to those of the sleep button
    const u64 buttons = 1;
    return down ? serviceDispatchIn(hiddbgGetServiceSession(), 131, buttons) : serviceDispatch(hiddbgGetServiceSession(), 132);
}

// caps:sc refuses all pictures on this console, 0x668ce. so this presses the capture button, which works in all games that allow
// it. the picture is in the album until it was read
static std::string TakeScreenshot(std::string* out, u32* size)
{
    if (!Overlay_OpenSdCard())
        return "Can't open the SD card";
    const std::string before = FindLastPicture();
    Result rc = hiddbgInitialize();
    if (R_FAILED(rc))
        return Fail("The console doesn't let plugins press the capture button", rc);
    rc = SetCaptureButton(true);
    if (R_SUCCEEDED(rc))
        svcSleepThread(100000000); // a long one records a video
    const Result released = SetCaptureButton(false);
    hiddbgExit();
    if (R_FAILED(rc) || R_FAILED(released))
        return Fail("Can't press the capture button", R_FAILED(rc) ? rc : released);

    std::string path;
    long last_size = 0;
    for (int i = 0; i < 60; i++)
    {
        svcSleepThread(100000000);
        const std::string now = FindLastPicture();
        struct stat info;
        if (now <= before || now.size() < 4 || now.compare(now.size() - 4, 4, ".jpg") != 0 || stat(now.c_str(), &info) != 0)
            continue;
        // once it doesn't grow anymore
        if (now == path && info.st_size != 0 && info.st_size == last_size)
            break;
        path = now;
        last_size = info.st_size;
    }
    if (path.empty())
        return "The console saved no picture on the SD card. This game may not allow them, or the album is set to be in the console's own memory";
    *out = path;
    *size = last_size;
    return "";
}

static struct
{
    bool                IsOpen, IsAdded;
    void*               Memory;
    HiddbgHdlsSessionId Session;
    HiddbgHdlsHandle    Handle;
} g_Pad;

static std::string RemovePad()
{
    if (!g_Pad.IsOpen)
        return "";
    if (g_Pad.IsAdded)
        hiddbgDetachHdlsVirtualDevice(g_Pad.Handle);
    hiddbgReleaseHdlsWorkBuffer(g_Pad.Session);
    hiddbgExit();
    free(g_Pad.Memory);
    g_Pad = {};
    return "";
}

// what is needed to see the controllers and to add one
static std::string OpenPads()
{
    if (g_Pad.IsOpen)
        return "";
    Result rc = hiddbgInitialize();
    if (R_FAILED(rc))
        return Fail("The console doesn't let plugins use its controllers", rc);
    static constexpr size_t size = 0x1000;
    g_Pad.Memory = memalign(0x1000, size);
    if (g_Pad.Memory == nullptr)
    {
        hiddbgExit();
        return "No memory for a controller";
    }
    memset(g_Pad.Memory, 0, size);
    rc = hiddbgAttachHdlsWorkBuffer(&g_Pad.Session, g_Pad.Memory, size);
    if (R_FAILED(rc))
    {
        hiddbgExit();
        free(g_Pad.Memory);
        g_Pad = {};
        return Fail("Can't use the controllers", rc);
    }
    g_Pad.IsOpen = true;
    return "";
}

static std::string AddPad()
{
    bool is_there = false;
    if (g_Pad.IsAdded && R_SUCCEEDED(hiddbgIsHdlsVirtualDeviceAttached(g_Pad.Session, g_Pad.Handle, &is_there)) && is_there)
        return "";
    RemovePad();
    if (const std::string error = OpenPads(); !error.empty())
        return error;
    HiddbgHdlsDeviceInfo info = {};
    info.deviceType = HidDeviceType_FullKey3;
    info.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
    info.singleColorBody = info.colorLeftGrip = info.colorRightGrip = 0xFF2D2D2D;
    info.singleColorButtons = 0xFFE6E6E6;
    const Result rc = hiddbgAttachHdlsVirtualDevice(&g_Pad.Handle, &info);
    if (R_FAILED(rc))
    {
        RemovePad();
        return Fail("Can't add a controller", rc);
    }
    g_Pad.IsAdded = true;
    svcSleepThread(1500000000); // until the game has seen it
    return "";
}

// one that is still there from before the plugin was started again
static std::string RemoveOldPad(u64 handle)
{
    const bool was_open = g_Pad.IsOpen;
    if (const std::string error = OpenPads(); !error.empty())
        return error;
    const HiddbgHdlsHandle old = { handle };
    const Result rc = hiddbgDetachHdlsVirtualDevice(old);
    if (!was_open)
        RemovePad();
    return R_FAILED(rc) ? Fail("Can't remove this controller", rc) : "";
}

static std::string ListPads(std::string* out)
{
    const bool was_open = g_Pad.IsOpen;
    if (const std::string error = OpenPads(); !error.empty())
        return error;
    static HiddbgHdlsStateList list;
    static HiddbgHdlsNpadAssignment order;
    list = {};
    order = {};
    const Result rc = hiddbgDumpHdlsStates(g_Pad.Session, &list), second = hiddbgDumpHdlsNpadAssignmentState(g_Pad.Session, &order);
    char line[256];
    snprintf(line, sizeof(line), "states 0x%x, %d. order 0x%x, %d. own %lx\n", rc, list.total_entries, second, order.total_entries, g_Pad.IsAdded ? g_Pad.Handle.handle : 0);
    if (!was_open)
        RemovePad();
    *out = line;
    for (int i = 0; i < 16 && i < list.total_entries; i++)
    {
        const auto& e = list.entries[i];
        snprintf(line, sizeof(line), "pad %lx type %d interface %d buttons %lx left %d %d right %d %d\n", e.handle.handle, e.device.deviceType, e.device.npadInterfaceType, e.state.buttons,
            e.state.analog_stick_l.x, e.state.analog_stick_l.y, e.state.analog_stick_r.x, e.state.analog_stick_r.y);
        *out += line;
    }
    for (int i = 0; i < 16 && i < order.total_entries; i++)
    {
        const auto& e = order.entries[i];
        snprintf(line, sizeof(line), "order %lx: %x %x %lx %x\n", e.handle.handle, e.unk_x8, e.unk_xc, e.unk_x10, e.unk_x18);
        *out += line;
    }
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
        const std::string error = kind == Job_GetName ? GetName(title, &name) : kind == Job_ListPads ? ListPads(&name) : kind == Job_Screenshot ? TakeScreenshot(&name, &size) : kind == Job_Press ? Press(input) : kind == Job_CloseGame ? CloseGame(title) : title != 0 ? RemoveOldPad(title) : RemovePad();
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

std::string Remote_TakeScreenshot(u64 offset, void* out, u32 max_size, u32* size, u64* total)
{
    *size = 0;
    if (offset == 0)
    {
        u32 whole = 0;
        g_Picture.clear();
        const std::string error = Run(Job_Screenshot, {}, &whole, 0, &g_Picture);
        if (!error.empty())
        {
            g_Picture.clear();
            return error;
        }
        g_PictureSize = whole;
    }
    if (g_Picture.empty() || offset >= g_PictureSize)
        return "There is no more of this picture";
    const std::string where = ", but it's in the album: " + g_Picture.substr(5);
    const u32 part = g_PictureSize - offset < max_size ? g_PictureSize - offset : max_size;
    FILE* f = fopen(g_Picture.c_str(), "rb");
    const bool is_read = f != nullptr && fseek(f, offset, SEEK_SET) == 0 && fread(out, 1, part, f) == part;
    if (f != nullptr)
        fclose(f);
    const u8* bytes = (const u8*)out;
    if (!is_read || (offset == 0 && (part < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8)))
    {
        g_Picture.clear();
        return "Can't read the picture" + where;
    }
    *size = part;
    *total = g_PictureSize;
    if (offset + part == g_PictureSize)
    {
        // only the one that this took
        remove(g_Picture.c_str());
        fsdevCommitDevice("sdmc");
        g_Picture.clear();
    }
    return "";
}

std::string Remote_Press(const PadInput& input) { return Run(Job_Press, input, nullptr); }
std::string Remote_RemovePad(u64 handle) { return handle == 0 && !g_Job.HasThread ? "" : Run(Job_RemovePad, {}, nullptr, handle); }
std::string Remote_GetName(u64 title, std::string* name) { return Run(Job_GetName, {}, nullptr, title, name); }
std::string Remote_ListPads(std::string* out) { return Run(Job_ListPads, {}, nullptr, 0, out); }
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
