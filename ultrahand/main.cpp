// talnx2.ovl, for ultrahand on the switch 2. the plugin draws its menu as always, and this shows it. it does what
// nx2-imgui does for a single plugin, with its code for the screen and the controllers, so both look the same
#include "../common/clock.h"
#include "../common/control.h"
#include "../common/input.h"
#include "../common/link.h"
#include "../common/raster.h"
#include "../common/ui.h"
#include "../overlay/plugins.h"
#include "../overlay/screen.h"
#include "../overlay/system.h"
#include "../plugin/log.h"
#include "guest.h"
#include "imgui.h"
#include <algorithm>
#include <kaihen.h>
#include <stdio.h>
#include <string.h>
#include <string>

extern "C"
{
    u32 __nx_applet_type = AppletType_None;
    u32 __nx_fs_num_sessions = 1;
    // the loader has a session for this program only
    void __appInit()
    {
        if (const Result rc = smInitialize(); R_FAILED(rc))
            diagAbortWithResult(rc);
    }
    void __appExit()
    {
        Log_Exit();
        smExit();
    }
}

static constexpr char MenuPath[] = "sdmc:/switch/.overlays/ovlmenu.ovl", MenuArgs[] = "ovlmenu.ovl --skipCombo";
static constexpr char ConfigPath[] = "sdmc:/config/ultrahand/config.ini";
static constexpr u64 MenuCombo = HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Minus;
static constexpr u64 ChatHoldMs = 275; // and the 225 ms before in.Chat
static constexpr u64 FrameNs = 16666667, BufferPollNs = 2000000, MinWaitNs = 1000000;
static constexpr u64 SystemCheckMs = 250, ModeCheckMs = 1000, DockSettleMs = 2000, CaptureMs = 600, BufferWaitMs = 100;
static constexpr u64 ConnectMs = 250, MessageMs = 2500; // it says that the plugin is missing after this
static constexpr int MaxFailedPresents = 5;

// ---- the plugin

static Result OpenPlugin(Service* out)
{
    Service ro, hen;
    Result rc = kaihenGetRoSession(&ro);
    if (R_SUCCEEDED(rc))
        rc = kaihenOpenHomebrewSession(&ro, &hen);
    if (R_FAILED(rc))
        return rc;
    HenPluginName name = {};
    strcpy(name.name, "talnx2");
    rc = henOpenPlugin(&hen, &name, out);
    serviceClose(&hen);
    return rc;
}

// gives the plugin a session with this program. from then on it asks what to draw, like it asks nx2-imgui
static Result Connect(Plugin* plugin)
{
    Service service;
    Result rc = OpenPlugin(&service);
    if (R_FAILED(rc))
        return rc;
    Handle server = INVALID_HANDLE, client = INVALID_HANDLE;
    rc = svcCreateSession(&server, &client, false, 0);
    if (R_SUCCEEDED(rc))
    {
        const u32 version = LinkVersion;
        rc = serviceDispatchIn(&service, GuestCommand_Show, version, .in_num_handles = 1, .in_handles = { client });
        svcCloseHandle(client); // the plugin has its own
        if (R_SUCCEEDED(rc))
            plugin->Session = server;
        else
            svcCloseHandle(server);
    }
    // not serviceClose, that waits for an answer. the plugin can already wait for one from here
    svcCloseHandle(service.session);
    return rc;
}

// ---- ultrahand

// if ultrahand's menu is on screen once it's back. other overlays do the same
static void SetReturnsToMenu(bool returns)
{
    if (!Overlay_OpenSdCard())
        return;
    FILE* f = fopen(ConfigPath, "rb");
    if (f == nullptr)
        return;
    std::string text;
    char part[0x400];
    for (size_t size; (size = fread(part, 1, sizeof(part), f)) > 0 && text.size() < 0x40000;)
        text.append(part, size);
    const bool ok = feof(f) && !ferror(f);
    fclose(f);
    const std::string from = returns ? "false" : "true", to = returns ? "true" : "false";
    size_t at = text.rfind("in_overlay", 0) == 0 ? 0 : text.find("\nin_overlay");
    if (!ok || at == std::string::npos)
        return;
    at = text.find('=', at);
    if (at == std::string::npos)
        return;
    at = text.find_first_not_of(" \t", at + 1);
    if (at == std::string::npos || text.compare(at, from.size(), from) != 0)
        return;
    text.replace(at, from.size(), to);
    Overlay_ReplaceFile(ConfigPath, "sdmc:/config/ultrahand/config.ini.talnx2", text.data(), text.size());
}

// ---- the menu

enum Leave
{
    Leave_No,
    Leave_Back,  // to where it was opened
    Leave_Close, // back to the game
};

struct Host
{
    OverlayStatus Status;
    MenuControl   Menu;
    u64           ChatHeldAt, StartedAt, ConnectAt, SystemCheckAt, ModeCheckAt, OpenAfter, CaptureUntil, BufferWaitSince;
    RunningPrograms Programs;
    SystemFocus   Focus;
    bool          IsOpen; // the layer
    bool          IsMessageShown, WantsBack;
    Result        ConnectError;
    RasterScene   Message;
    RasterContent Buffers[ScreenBufferCount], OnScreen;
    bool          HasPicture, NeedsDraw;
    int           FailedPresents;
};
static Host g_Host;

static bool Open(Host& h)
{
    bool handheld = false;
    Result rc = System_IsHandheld(&handheld);
    if (R_SUCCEEDED(rc))
        rc = Screen_Open();
    if (R_FAILED(rc))
    {
        Overlay_Log("can't open the screen: 0x%x. is nx2-imgui still running?", rc);
        return false;
    }
    bool light = false;
    (void)System_IsLight(&light);
    h.Programs = System_FindPrograms();
    h.Focus = System_FindFocus();
    h.Status = { .Handheld = handheld, .LightTheme = light, .Width = ScreenWidth, .Height = ScreenHeight, .GamePid = h.Programs.Game };
    memset(h.Buffers, 0, sizeof(h.Buffers));
    memset(&h.OnScreen, 0, sizeof(h.OnScreen));
    h.HasPicture = false;
    h.NeedsDraw = h.IsOpen = true;
    h.FailedPresents = 0;
    h.BufferWaitSince = h.CaptureUntil = 0;
    h.ModeCheckAt = NowMs() + ModeCheckMs;
    return true;
}

static void Close(Host& h)
{
    if (h.IsOpen)
        Screen_Close();
    h.IsOpen = false;
}

static const char* GetProblem(const Host& h)
{
    if (h.ConnectError == GuestResult_Busy)
        return "nx2-imgui shows the menu already.\nStop it to use Ultrahand.";
    return "The plugin of TalNX2 doesn't answer.\nIt has to be in /kaihen/plugins/talnx2,\nfrom version 1.13 or later.";
}

// nothing else can say why there is no menu
static void DrawMessage(Host& h, const InputState& in)
{
    if (ImGui::GetCurrentContext() == nullptr)
        Ui_Init();
    Ui_Draw(in, h.Status, [&]
    {
        ImGui::SetNextWindowPos(ImVec2(640, 360), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::Begin("TalNX2", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextUnformatted(GetProblem(h));
        ImGui::Spacing();
        ImGui::TextDisabled("B: back");
        ImGui::End();
    });
    h.Message = Raster_GetScene(ImGui::GetDrawData());
    h.NeedsDraw = true;
}

static void AddInput(Plugin& plugin, const InputState& in)
{
    const InputState* last = plugin.InputCount > 0 ? &plugin.Inputs[plugin.InputCount - 1] : nullptr;
    const bool changed = last == nullptr || in.Buttons != last->Buttons || in.Touching != last->Touching;
    if (changed && plugin.InputCount < MaxInputs)
        plugin.InputCount++;
    plugin.Inputs[plugin.InputCount - 1] = in;
}

static void Ask(Host& h, Plugin& plugin, const InputState& in)
{
    if (!plugin.Wanted.Menu)
    {
        plugin.Wanted = { true, false };
        plugin.Opened = true;
        plugin.HasPicture = false;
        plugin.InputCount = 0;
    }
    AddInput(plugin, in);
    if (plugin.State != PluginState_Waiting)
        return;
    DrawRequest request = {};
    request.Input = plugin.Inputs[0];
    std::copy(plugin.Inputs + 1, plugin.Inputs + plugin.InputCount, plugin.Inputs);
    plugin.InputCount--;
    request.Status = h.Status;
    request.Menu = true;
    request.Opened = plugin.Opened;
    plugin.Opened = false;
    Plugins_Ask(plugin, request);
}

// false if it has to be tried again soon
static bool Draw(Host& h)
{
    h.NeedsDraw |= Plugins_TakeChanges();
    if (!h.NeedsDraw)
        return true;
    ScreenBuffer buffer;
    const u64 now = NowMs();
    if (!Screen_GetBuffer(&buffer))
    {
        if (h.BufferWaitSince == 0)
            h.BufferWaitSince = now;
        if (now - h.BufferWaitSince < BufferWaitMs)
            return false;
    }
    h.BufferWaitSince = 0;
    h.NeedsDraw = false;
    static constexpr RasterTarget target = { ScreenWidth, ScreenHeight };
    const Plugin& plugin = g_Plugins[0];
    const RasterScene scene = plugin.IsShown() ? plugin.Picture.GetScene() : h.IsMessageShown ? h.Message : RasterScene{};
    static RasterContent content;
    Raster_GetContent(target, scene, &content);
    if (h.HasPicture && content == h.OnScreen)
        return true;
    Raster_Draw(target, scene, Raster_FindChanges(target, h.Buffers[buffer.Index], content), buffer.Pixels, ScreenStripHeight, Screen_Copy);
    h.Buffers[buffer.Index] = content;
    if (const Result rc = Screen_Present(); R_FAILED(rc))
    {
        if (h.FailedPresents++ == 0)
            Overlay_Log("can't show a picture: 0x%x", rc);
        h.NeedsDraw = true;
        return false;
    }
    h.OnScreen = content;
    h.HasPicture = true;
    h.FailedPresents = 0;
    return true;
}

static void CheckSystem(Host& h, const InputState& in, u64 now)
{
    if (now >= h.SystemCheckAt)
    {
        h.SystemCheckAt = now + SystemCheckMs;
        h.Programs = System_FindPrograms();
        h.Status.GamePid = h.Programs.Game;
        // only once there is something to use. if it gets stuck before that, the console still works
        if (g_Plugins[0].IsShown() || h.IsMessageShown)
            Input_Block(true);
    }
    if (now >= h.ModeCheckAt)
    {
        h.ModeCheckAt = now + ModeCheckMs;
        h.Focus = System_FindFocus();
        bool handheld = h.Status.Handheld;
        if (R_SUCCEEDED(System_IsHandheld(&handheld)) && handheld != h.Status.Handheld)
        {
            // the system sets up the new screen first
            Close(h);
            h.OpenAfter = now + DockSettleMs;
            return;
        }
    }
    if (in.Capture)
        h.CaptureUntil = now + CaptureMs;
    if (!h.HasPicture || now < h.CaptureUntil)
        Screen_Hide();
    else if (const Result rc = Screen_Show(h.Programs.Game != 0 && h.Focus.Game ? h.Programs.Game : h.Programs.Home); R_FAILED(rc))
    {
        Overlay_Log("can't show the layer: 0x%x", rc);
        h.FailedPresents = MaxFailedPresents;
    }
}

static Leave Run(Host& h)
{
    Plugin& plugin = g_Plugins[0];
    h.StartedAt = NowMs();
    // the button that opened it is still down
    h.Menu.Open = h.Menu.BlockGame = true;
    h.Menu.HoldInput();
    h.ChatHeldAt = UINT64_MAX;
    bool chat_was_up = false, was_connected = false;
    while (true)
    {
        const u64 start = NowNs(), now = start / 1000000;
        const InputState in = Input_Read();
        chat_was_up |= !in.Chat;
        if (!in.Chat || !chat_was_up)
            h.ChatHeldAt = now + ChatHoldMs;
        const bool any = in.Buttons != 0 || in.Touching;
        h.Menu.Update({ (chat_was_up && now >= h.ChatHeldAt) || (h.Menu.PassInput && (in.Buttons & MenuCombo) == MenuCombo), any, in.Home || in.Power });
        if (!h.Menu.Open)
            return Leave_Close;

        if (!h.IsOpen && now >= h.OpenAfter && !Open(h))
            return Leave_Close;
        if (h.IsOpen)
            CheckSystem(h, in, now);
        if (h.FailedPresents >= MaxFailedPresents)
            return Leave_Close;

        if (plugin.Session == INVALID_HANDLE)
        {
            if (was_connected)
            {
                // it was updated or stopped. it's there again in a moment
                was_connected = false;
                h.StartedAt = now;
                h.NeedsDraw = true;
            }
            if (now >= h.ConnectAt)
            {
                h.ConnectAt = now + ConnectMs;
                h.ConnectError = Connect(&plugin);
            }
        }
        if (plugin.IsConnected())
        {
            was_connected = true;
            h.IsMessageShown = false;
            if (plugin.Leave != MenuLeave_None)
                return plugin.Leave == MenuLeave_Back ? Leave_Back : Leave_Close;
            Ask(h, plugin, h.Menu.PassInput ? in : InputState{});
        }
        else if (now - h.StartedAt >= MessageMs)
        {
            h.IsMessageShown = true;
            DrawMessage(h, h.Menu.PassInput ? in : InputState{});
            if (h.Menu.PassInput && (in.Buttons & HidNpadButton_B) != 0)
                return Leave_Back;
        }

        bool drawn = !h.IsOpen;
        const u64 deadline = start + FrameNs;
        do
        {
            if (!drawn && !Plugins_AreDrawing())
                drawn = Draw(h);
            const u64 time = NowNs(), left = time + MinWaitNs < deadline ? deadline - time : MinWaitNs;
            Plugins_Wait(h.BufferWaitSince != 0 ? std::min(left, BufferPollNs) : left);
        } while (NowNs() < deadline);
        if (!drawn)
            Draw(h);
    }
}

int main(int argc, char** argv)
{
    Log_SetName("talnx2-ovl");
    // opened by its own buttons, and not from ultrahand's list
    if (std::any_of(argv + std::min(argc, 1), argv + argc, [](const char* arg) { return strcmp(arg, "--direct") == 0; }))
        SetReturnsToMenu(false);
    Host& h = g_Host;
    Leave leave = Leave_Close;
    Result rc = Screen_Init();
    if (R_SUCCEEDED(rc))
        rc = Input_Init();
    if (R_SUCCEEDED(rc))
    {
        leave = Run(h);
        // the game must not see the button that closed it
        Close(h);
        for (const u64 end = NowMs() + 1000; NowMs() < end; svcSleepThread(FrameNs))
        {
            const InputState in = Input_Read();
            if (in.Buttons == 0 && !in.Touching)
                break;
        }
        Input_Block(false);
        Input_Exit();
    }
    else
        Overlay_Log("can't start: 0x%x. ultrahand needs at least 32 MB of overlay memory", rc);
    Plugins_Exit();
    if (leave == Leave_Close)
        SetReturnsToMenu(false);
    envSetNextLoad(MenuPath, MenuArgs);
    return 0;
}
