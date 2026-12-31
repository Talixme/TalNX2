// a menu with switches for the cheats of a trainer file, and a server for the program on the pc
#include "engine.h"
#include "files.h"
#include "icon.h"
#include "install.h"
#include "log.h"
#include "nx2-imgui/overlay.h"
#include "remote.h"
#include "online.h"
#include "scan.h"
#include "server.h"
#include "theme.h"
#include "trainer.h"
#include <algorithm>
#include <atomic>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

extern "C" { size_t __nx_heap_size = 0xA00000; }

extern const char AppVersion[] = "1.13.0";
static constexpr u64 LookAgainNs = 600000000000; // on github, when the menu opens again
static constexpr u64 StopNs = 4000000000; // kaihen gives a plugin 5 seconds to end

static std::atomic<bool> g_IsStarted, g_WantsStop, g_HasStopped;
static std::atomic<int> g_CheatCount; // that are on in the game
static Mutex    g_Lock;
static GameInfo g_Game;
static bool     g_IsInstalled;
static std::atomic<bool> g_WantsInstall32; // with the next one
static std::atomic<bool> g_WantsInstall, g_WantsRemove, g_WantsStart, g_WasOpened; // the last two are set when the menu opens
static std::string g_Message;
static std::vector<CheatFile> g_Files; // for this version of the game
static int      g_OtherFiles;
static std::atomic<bool> g_IsAutomatic = true;
static std::atomic<int> g_WantsAutomatic = -1; // 0 or 1 to change it
static std::atomic<bool> g_IsOnlineAutomatic, g_WantsLook, g_WantsUpdate, g_WantsVersion; // look for cheats on github, take the ones there, and the new version of the plugin
static std::atomic<int> g_WantsOnline = -1; // 0 or 1 to change it
static std::string g_FileName; // the one that is loaded
static std::atomic<bool> g_WantsFiles, g_WantsReload;
static u64 g_Title; // of g_Game, see Install_FindTitle
static std::atomic<u32> g_BarColor = Icon_DefaultColor; // from the icon of the game
static std::atomic<int> g_WantedFile = -1;
static std::string g_WantedOther; // cheats for another version, the name on github. with the lock
static std::atomic<bool> g_WantsNoOther; // removes them

static std::atomic<bool> g_IsRight = true, g_SavesSide; // the side of the screen where the menu is
static void LoadSide();
static void SaveSide();

static void SetMessage(const std::string& text)
{
    mutexLock(&g_Lock);
    g_Message = text;
    mutexUnlock(&g_Lock);
}

void Server_FilesChanged() { g_WantsFiles = true; }

static void FindFiles(const std::string& build)
{
    int others;
    const std::vector<CheatFile> files = Files_FindCheats(build, &others);
    mutexLock(&g_Lock);
    g_Files = files;
    g_OtherFiles = others;
    mutexUnlock(&g_Lock);
}

static void LoadFile(const std::string& name)
{
    std::string text;
    std::string error = "can't read it";
    Trainer_Unload();
    if (Files_Read(std::string(CheatFolder) + '/' + name, &text))
        error = strcasecmp(Files_GetField(text, "build").c_str(), Files_GetBuild(name).c_str()) == 0 ? Trainer_Load(text) : "the name has the wrong build ID";
    mutexLock(&g_Lock);
    g_FileName = name;
    g_Message = error.empty() ? "" : name + ": " + error;
    mutexUnlock(&g_Lock);
}

// only the work thread changes the list
static void LoadFirstFile()
{
    if (!g_Files.empty())
        LoadFile(g_Files[0].Name);
}

static std::string GetLastPath(const std::string& build) { return "/talnx2/last/" + build + ".txt"; }

// what is on and the values, for the next start of the game
static void SaveLast()
{
    if (std::string build, text; Trainer_TakeLast(&build, &text))
        Files_Save(GetLastPath(build), text, false);
}

static void CountCheats()
{
    int count = 0;
    for (const CheatView& cheat : Trainer_Get().Cheats)
        count += cheat.IsApplied;
    g_CheatCount = count;
}

// the game goes on without the plugin, and nothing could turn them off then
static void TurnOffCheats()
{
    Trainer_Unload();
    while (Trainer_Update()) {}
    Command clear = { .Op = TalOp_Clear };
    Engine_Run(clear);
}

// everything that talks to the game or the sd card, so that the menu never waits
static void WorkThread(void*)
{
    // opening the sd card while the console starts can hang it. the menu starts this earlier
    for (int i = 0; i < 300 && !g_IsStarted && !g_WantsStop; i++)
        svcSleepThread(LogSafeNs / 300);
    if (g_WantsStop)
    {
        g_HasStopped = true;
        return;
    }
    g_IsStarted = true;
    if (const Result rc = Server_Start(); R_FAILED(rc))
        Overlay_Log("can't start the server: 0x%x", rc);
    u64 pid = 0, asked_at = 0, saved_at = 0;
    bool is_loaded = false, was_tried = false;
    // on github, for cheats and a new version of the plugin
    bool looks_cheats = false, looks_version = false, was_asked = false;
    u64 cheats_at = 0, version_at = 0;
    LoadSide();
    Files_Tidy();
    g_IsOnlineAutomatic = Online_IsAutomatic();
    u64 prepared_at = 0;
    while (!g_WantsStop)
    {
        const u64 now = armTicksToNs(armGetSystemTick());
        if (asked_at == 0 || now > asked_at + 2000000000)
        {
            asked_at = now;
            const GameInfo game = Engine_GetInfo();
            std::string name;
            const u64 title = Install_FindTitle(game, &name);
            const bool is_installed = !game.IsFromFlow && game.ProgramId != 0 && (game.Error == TalError_NoHelper || game.Error == TalError_OldHelper || game.Error == TalError_NoAccess) && Install_IsAdded(game.ProgramId);
            mutexLock(&g_Lock);
            g_Game = game;
            g_Title = title;
            g_IsInstalled = is_installed;
            mutexUnlock(&g_Lock);
            if (static u64 icon_title; icon_title != title)
            {
                icon_title = title;
                const u32 color = title != 0 ? Icon_FindColor(title) : 0;
                g_BarColor = color != 0 ? color : Icon_DefaultColor;
            }
            // a game that starts next has it then. nothing is changed while one runs, except at the first time
            if (prepared_at == 0 || (now > prepared_at + 15000000000 && (game.Pid == 0 || (game.IsFromFlow && game.Error != 0))))
            {
                prepared_at = now;
                g_IsAutomatic = Install_IsAutomatic();
                if (const int count = Install_Prepare(); count != 0)
                    Overlay_Log("the helper is new in %d folders", count);
            }
            if (game.Pid != pid)
            {
                SaveLast();
                pid = game.Pid;
                is_loaded = was_tried = looks_cheats = false;
                cheats_at = 0;
                Online_Reset();
                g_WantsStart = false;
                Trainer_Forget();
                Trainer_Unload();
                Scan_End();
                mutexLock(&g_Lock);
                g_Message.clear();
                g_FileName.clear();
                g_Files.clear();
                g_WantedOther.clear();
                g_OtherFiles = 0;
                mutexUnlock(&g_Lock);
            }
            if (!is_loaded && !game.BuildId.empty() && game.Error == 0)
            {
                is_loaded = true;
                // what an earlier start of the plugin left on. the file starts with everything off
                Command clear = { .Op = TalOp_Clear };
                Engine_Run(clear);
                std::string last;
                Files_Read(GetLastPath(game.BuildId), &last);
                Trainer_SetLast(game.BuildId, last);
                FindFiles(game.BuildId);
                if (Trainer_Get().Cheats.empty())
                    LoadFirstFile();
            }
        }
        if (is_loaded)
        {
            const bool reloads = g_WantsReload.exchange(false);
            if (g_WantsFiles.exchange(false) || reloads)
                FindFiles(Engine_GetInfo().BuildId);
            // what is on stays on when only the list is new
            const int wanted = g_WantedFile.exchange(-1);
            if (wanted >= 0 && wanted < (int)g_Files.size())
                LoadFile(g_Files[wanted].Name);
            else if (reloads)
            {
                bool is_there = false;
                for (const CheatFile& file : g_Files)
                    is_there |= file.Name == g_FileName;
                if (is_there)
                    LoadFile(std::string(g_FileName));
                else
                    LoadFirstFile();
            }
            else if (Trainer_Get().Cheats.empty() && g_FileName.empty())
                LoadFirstFile();
        }
        if (g_SavesSide.exchange(false))
            SaveSide();
        if (const int wanted = g_WantsOnline.exchange(-1); wanted >= 0)
        {
            Online_SetAutomatic(wanted != 0);
            g_IsOnlineAutomatic = wanted != 0;
        }
        // by itself when the menu opens, but not each time
        if (g_WasOpened.exchange(false) && g_IsOnlineAutomatic)
        {
            looks_cheats |= cheats_at == 0 || now > cheats_at + LookAgainNs;
            looks_version |= version_at == 0 || now > version_at + LookAgainNs;
        }
        if (g_WantsLook.exchange(false))
            looks_cheats = looks_version = was_asked = true;
        const bool is_online = !Server_GetState().Address.empty(), updates = g_WantsUpdate.exchange(false);
        if (g_WantsNoOther.exchange(false) && is_loaded && !Trainer_Get().From.empty() && !g_FileName.empty())
        {
            const std::string error = Files_Delete(std::string(CheatFolder) + '/' + g_FileName);
            SetMessage(error);
            Trainer_Unload();
            mutexLock(&g_Lock);
            g_FileName.clear();
            mutexUnlock(&g_Lock);
            FindFiles(Engine_GetInfo().BuildId);
            looks_cheats = was_asked = true; // offers them again
        }
        mutexLock(&g_Lock);
        const std::string other = g_WantedOther;
        mutexUnlock(&g_Lock);
        if (const std::string build = g_Game.BuildId; !build.empty() && !other.empty() && Online_Start(build, false, g_Title, "", other))
        {
            mutexLock(&g_Lock);
            g_WantedOther.clear();
            mutexUnlock(&g_Lock);
        }
        else if (!build.empty() && ((looks_cheats && (is_online || was_asked)) || updates))
        {
            static u64 named;
            static std::string game_name; // finds cheats for other versions and regions
            if (named != g_Title)
            {
                named = g_Title;
                game_name.clear();
                Remote_GetName(named, &game_name);
            }
            if (Online_Start(build, updates, g_Title, game_name))
            {
                looks_cheats = was_asked = false;
                cheats_at = now;
            }
            else if (updates) // it's busy with something else. the next time then
                g_WantsUpdate = true;
        }
        // cheats come first
        if (g_WantsVersion.exchange(false) && !Online_StartUpdate(true))
            g_WantsVersion = true;
        if (looks_version && is_online && Online_StartUpdate(false))
        {
            looks_version = false;
            version_at = now;
        }
        if (std::string name; is_loaded && Online_TakeFile(&name))
        {
            FindFiles(Engine_GetInfo().BuildId);
            LoadFile(name);
        }
        // in nx2-flow's game loader it's ready without a restart, when it's needed for the first time
        const bool wants_start = !was_tried && g_WantsStart;
        if (const bool wants_install = g_WantsInstall.exchange(false); wants_install || wants_start)
        {
            u64 title;
            const GameInfo now = Engine_GetInfo();
            const bool is_missing = now.Error == TalError_NoHelper || now.Error == TalError_OldHelper || now.Error == TalError_NoAccess;
            if (is_missing && now.IsFromFlow)
            {
                const std::string reason = Install_StartInFlow(&title);
                // the menu has to be opened again for the next try
                was_tried = reason != StartingText;
                g_WantsStart = false;
                if (!reason.empty())
                    Overlay_Log("can't start the helper: %s", reason.c_str());
                // the menu of nx2-flow is homebrew too, and has no game
                if (title != 0 && was_tried && !reason.empty())
                {
                    const std::string error = Install_AddToFlow(&title);
                    SetMessage(reason + (error.empty() ? ". It works after you close the game and start it again in nx2-flow" : ". " + error));
                }
                else if (wants_install || reason.empty())
                    SetMessage(reason);
                asked_at = 0;
            }
            else if (is_missing && wants_install)
            {
                const std::string error = Install_Add(now.ProgramId, g_WantsInstall32);
                SetMessage(!error.empty() ? error : "Added. Close the game and start it again");
                asked_at = 0;
            }
        }
        if (const int wanted = g_WantsAutomatic.exchange(-1); wanted >= 0)
        {
            Install_SetAutomatic(wanted != 0);
            g_IsAutomatic = wanted != 0;
            prepared_at = 1;
            asked_at = 0;
        }
        if (g_WantsRemove.exchange(false))
        {
            g_IsAutomatic = false;
            const int count = Install_RemoveAll();
            SetMessage(count < 0 ? "Can't remove it from all games" : "Removed from " + std::to_string(count) + " games");
            asked_at = 0;
        }
        if (now > saved_at + 2000000000)
        {
            saved_at = now;
            SaveLast();
        }
        const bool has_more = Trainer_Update();
        CountCheats();
        if (!has_more)
            svcSleepThread(50000000);
    }
    SaveLast();
    TurnOffCheats();
    g_HasStopped = true;
}

// ---- the menu

static bool g_ShowsOptions, g_IsSideReady; // only for the thread that draws
static int g_Tab, g_TabCount;
static u32 g_TabGeneration;
static const char LeftFlag[] = "sdmc:/talnx2/menu-left"; // it's at the right without this file

static void LoadSide()
{
    struct stat info;
    g_IsRight = !Overlay_OpenSdCard() || stat(LeftFlag, &info) != 0;
}

static void SaveSide()
{
    if (!Overlay_OpenSdCard())
        return;
    mkdir("sdmc:/talnx2", 0777);
    if (g_IsRight)
        remove(LeftFlag);
    else if (FILE* f = fopen(LeftFlag, "wb"); f != nullptr)
        fclose(f);
    fsdevCommitDevice("sdmc");
}

static void SwitchSide()
{
    g_IsRight = !g_IsRight;
    g_SavesSide = true;
}

static void SetOptions(bool is_shown)
{
    g_ShowsOptions = is_shown;
    ShowPage(is_shown ? Page_Options : g_Tab);
}

static bool IsEditing() { return ImGui::IsAnyItemActive() || ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup); }

// a line of small text with a dot in front of it
static void DrawState(ImU32 color, const std::string& text)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = GetTextSize(g_TextFont, SmallText, text.c_str(), Width - 16).y;
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddCircleFilled(ImVec2(pos.x + 5, pos.y + 9), 4, color, 24);
    list->AddText(g_TextFont, SmallText, ImVec2(pos.x + 16, pos.y), DimColor, text.c_str(), nullptr, Width - 16);
    ImGui::Dummy(ImVec2(Width, height));
}

// a finger can tap what the controller has a button for
static bool TapArea(const char* id, ImVec2 pos, ImVec2 size)
{
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    const bool pressed = ImGui::InvisibleButton(id, size);
    ImGui::PopItemFlag();
    return pressed;
}

static void DrawHeader(const GameInfo& game, const TrainerView& trainer)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    // the side it goes to
    static constexpr float key_width = 34, side_width = key_width + 30, side_height = 30;
    const ImVec2 side(pos.x + Width - side_width, ImGui::GetWindowPos().y + (BarHeight - side_height) / 2);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(side, ImVec2(side.x + side_width, side.y + side_height), IM_COL32(0, 0, 0, 70), side_height / 2);
    const float arrow = g_IsRight ? side.x + 15 : side.x + side_width - 15, tip = g_IsRight ? -3 : 3, middle = side.y + side_height / 2;
    const ImVec2 points[] = { ImVec2(arrow - tip, middle - 6), ImVec2(arrow + tip, middle), ImVec2(arrow - tip, middle + 6) };
    list->AddPolyline(points, 3, IM_COL32_WHITE, 2);
    DrawCentered(ImVec2(g_IsRight ? side.x + 42 : side.x + 22, middle), g_BoldFont, 15, IM_COL32_WHITE, "R3");
    if (TapArea("side", side, ImVec2(side_width, side_height)))
        SwitchSide();
    const bool has_title = !trainer.Cheats.empty() && !trainer.Title.empty() && !g_ShowsOptions;
    const char* title = g_ShowsOptions ? "Options" : has_title ? trainer.Title.c_str() : "TalNX2";
    // long ones get smaller first
    float size = TitleText;
    while (size > 18 && GetTextSize(g_BoldFont, size, title).x > side.x - Gap - pos.x)
        size -= 2;
    DrawText(ImVec2(pos.x, side.y + (side_height - size) / 2 - 3), side.x - Gap, g_BoldFont, size, IM_COL32_WHITE, title);
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() || part.empty() ? "" : "  \xC2\xB7  ") + part; };
    if (g_ShowsOptions)
    {
        add(std::string("TalNX2 ") + AppVersion);
        add(game.BuildId.empty() ? "" : "Build ID " + game.BuildId);
    }
    else if (game.Pid != 0)
    {
        char id[32];
        snprintf(id, sizeof(id), "%016lX", (unsigned long)g_Title);
        add(id);
        add(trainer.Version.empty() || !trainer.From.empty() ? game.BuildId : trainer.Version);
        add(trainer.Author.empty() ? "" : "by " + trainer.Author);
    }
    const float y = ImGui::GetWindowPos().y + BarHeight + BarGap + 14;
    DrawText(ImVec2(pos.x, y), pos.x + Width, g_TextFont, SmallText, DimColor, text.empty() ? "Cheats for your games" : text.c_str());
    ImGui::SetCursorScreenPos(ImVec2(pos.x, y + 28));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SetCursorScreenPos(ImVec2(pos.x, y + 28));
}

static void DrawStatus(const GameInfo& game)
{
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 4);
    if (game.Pid == 0)
        DrawState(DimColor, "No game is running");
    else if (game.Error == TalError_None)
        DrawState(GoodColor, "Helper is running");
    else
        DrawState(BusyColor, GetErrorText(game.Error));
    const ServerState server = Server_GetState();
    if (!server.Error.empty())
        DrawState(ErrorColor, "No connection for the PC: " + server.Error);
    else if (server.Address.empty())
        DrawState(BusyColor, "No network. Connect the console to use the PC program");
    else
        DrawState(server.Client.empty() ? DimColor : GoodColor, server.Address + ':' + std::to_string(ServerPort) + (server.Client.empty() ? "  Waiting for the PC program" : "  PC connected: " + server.Client));
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, 0));
}

static void DrawInstall(const GameInfo& game)
{
    const bool is_closed = game.Error == TalError_NoAccess && game.ProgramId != 0;
    if (game.Error != TalError_NoHelper && game.Error != TalError_OldHelper && !is_closed)
        return;
    if (g_IsInstalled)
        ImGui::TextUnformatted("Close the game and start it again to use cheats");
    else if (is_closed)
    {
        // kaihen has no connection to switch 1 games, and nothing tells which kind it is. a game doesn't start with the wrong one
        for (const bool is_32_bit : { false, true })
        {
            if (is_32_bit)
                ImGui::SameLine(0, Gap);
            if (MainButton(is_32_bit ? "Add 32-bit helper" : "Add 64-bit helper", ImVec2((Width - Gap) / 2, ControlHeight)))
            {
                g_WantsInstall32 = is_32_bit;
                g_WantsInstall = true;
            }
        }
        SmallHint("Most Switch 1 games are 64-bit. With the wrong one the game doesn't start.");
        return;
    }
    else if (MainButton(game.IsFromFlow ? "Start cheats" : "Add helper to this game", ImVec2(Width, ControlHeight)))
        g_WantsInstall = true;
    SmallHint("Save your game first. Don't play online with it.");
}

static constexpr float ValueWidth = 220, ValueHeight = ControlHeight + 8;

// inside of the card of its cheat
static void DrawValue(u32 cheat, u32 index, const CheatValue& value, float indent)
{
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::PushID(index);
    DrawText(ImVec2(start.x + indent + CardPadding, start.y + (ControlHeight - SmallText) / 2 - 1), start.x + ListWidth - CardPadding - ValueWidth - Gap, g_TextFont, SmallText + 1, DimColor, value.Name.c_str());
    ImGui::SetCursorScreenPos(ImVec2(start.x + ListWidth - 8 - ValueWidth, start.y));
    ImGui::SetNextItemWidth(ValueWidth);
    if (!value.Names.empty())
    {
        std::string now = FormatValue(value.Type, value.Bits);
        for (const ValueName& name : value.Names)
            if (name.Bits == value.Bits)
                now = name.Name;
        // fits below or above it, the rest scrolls
        if (ImGui::BeginCombo("##value", now.c_str(), ImGuiComboFlags_HeightRegular))
        {
            for (const ValueName& name : value.Names)
            {
                const bool is_chosen = name.Bits == value.Bits;
                if (ImGui::Selectable(name.Name.c_str(), is_chosen, 0, ImVec2(0, ControlHeight - 8)))
                    Trainer_SetValue(cheat, index, name.Bits);
                if (is_chosen)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }
    else if (value.Type >= TalType_F32)
    {
        double number = ToDouble(value.Type, value.Bits);
        const double step = value.Max - value.Min > 0 && value.Max - value.Min <= 5 ? 0.1 : 1;
        if (ImGui::InputDouble("##value", &number, step, step * 10, "%.6g", ImGuiInputTextFlags_EnterReturnsTrue) && isfinite(number))
            Trainer_SetValue(cheat, index, FromDouble(value.Type, number));
    }
    else
    {
        static constexpr ImGuiDataType types[] = { ImGuiDataType_U8, ImGuiDataType_U16, ImGuiDataType_U32, ImGuiDataType_U64, ImGuiDataType_S8, ImGuiDataType_S16, ImGuiDataType_S32, ImGuiDataType_S64 };
        u64 bits = value.Bits;
        const u64 step = 1, fast = 10;
        if (ImGui::InputScalar("##value", types[value.Type], &bits, &step, &fast, nullptr, ImGuiInputTextFlags_EnterReturnsTrue))
            Trainer_SetValue(cheat, index, bits);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + ValueHeight));
}

// a tap next to it or b says no
static void DrawSaveQuestion(u32 index, const CheatView& cheat, bool is_other)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ImFloor(screen.x / 2), ImFloor(screen.y / 2)), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Gap, 10));
    if (ImGui::BeginPopup("save", ImGuiWindowFlags_AlwaysAutoResize))
    {
        const float width = 420;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::PushFont(g_BoldFont, HeadText);
        ImGui::TextUnformatted(cheat.Name.c_str());
        ImGui::PopFont();
        ImGui::TextColored(ImColor(BusyColor), is_other ? "This changes your save for good, and it was made for another version. It can damage your save. Make a copy of it first." : "This changes your save for good. Turning it off doesn't undo it. Make a copy of your save first.");
        if (ImGui::Button("Cancel", ImVec2((width - Gap) / 2, ControlHeight)))
            ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine(0, Gap);
        if (MainButton("Turn on", ImVec2((width - Gap) / 2, ControlHeight)))
        {
            Trainer_SetOn(index, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

static void DrawCheat(u32 index, const CheatView& cheat, int depth, bool is_other)
{
    static constexpr float step = 18;
    const float indent = depth * step;
    ImGui::PushID(index);
    const bool has_error = !cheat.Error.empty();
    const std::string note = has_error ? cheat.Error : cheat.ChangesSave ? "Changes your save" + (cheat.Note.empty() ? "" : ". " + cheat.Note) : cheat.Note;
    const ImVec2 start = ImGui::GetCursorPos();
    const float more = cheat.Values.size() * ValueHeight;
    if (Card("row", cheat.Name.c_str(), note.c_str(), has_error ? ErrorColor : cheat.ChangesSave ? BusyColor : DimColor, Card_Switch, cheat.IsOn, indent, more))
    {
        if (cheat.ChangesSave && !cheat.IsOn)
            ImGui::OpenPopup("save");
        else
            Trainer_SetOn(index, !cheat.IsOn);
    }
    const float end = ImGui::GetCursorPosY() + more;
    DrawSaveQuestion(index, cheat, is_other);
    ImGui::SetCursorPos(ImVec2(start.x, end - more));
    for (u32 i = 0; i < cheat.Values.size(); i++)
        DrawValue(index, i, cheat.Values[i], indent);
    ImGui::SetCursorPos(ImVec2(start.x, end));
    ImGui::Dummy(ImVec2(0, 0)); // and the gap to the next one
    ImGui::PopID();
}

// ---- tabs, one for each group of cheats


static void ShowTab(int tab, bool shows_highlight)
{
    g_Tab = (tab + g_TabCount) % g_TabCount;
    ShowPage(g_Tab);
    g_ShowsHighlight = shows_highlight;
}

static const std::string& GetGroup(const TrainerView& trainer, int cheat)
{
    for (int i = 0; trainer.Cheats[cheat].Parent >= 0 && i < 8; i++)
        cheat = trainer.Cheats[cheat].Parent;
    return trainer.Cheats[cheat].Group;
}

// the names, in the order of the file. the same one can be there twice
static std::vector<std::string> GetTabs(const TrainerView& trainer)
{
    std::vector<std::string> tabs;
    for (int i = 0; i < (int)trainer.Cheats.size(); i++)
        if (const std::string& group = GetGroup(trainer, i); std::find(tabs.begin(), tabs.end(), group) == tabs.end() && tabs.size() < MaxTabs)
            tabs.push_back(group);
    return tabs;
}

static void DrawTabs(const TrainerView& trainer, const std::vector<std::string>& tabs)
{
    static constexpr float key = 24, padding = 13, space = 4;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float left = pos.x + key + 8, right = pos.x + Width - key - 8, y = pos.y + (TabsHeight - key) / 2;
    ImDrawList* list = ImGui::GetWindowDrawList();
    DrawKey(ImVec2(pos.x, y), key, "L");
    DrawKey(ImVec2(pos.x + Width - key, y), key, "R");
    if (TapArea("last tab", ImVec2(pos.x - 8, pos.y - 4), ImVec2(key + 14, TabsHeight + 8)))
        ShowTab(g_Tab - 1, false);
    if (TapArea("next tab", ImVec2(pos.x + Width - key - 6, pos.y - 4), ImVec2(key + 14, TabsHeight + 8)))
        ShowTab(g_Tab + 1, false);
    float widths[MaxTabs], total = -space, before = 0;
    for (int i = 0; i < (int)tabs.size(); i++)
    {
        widths[i] = ImCeil(GetTextSize(g_TextFont, 15, tabs[i].empty() ? "Other" : tabs[i].c_str()).x) + 2 * padding;
        if (i < g_Tab)
            before += widths[i] + space;
        total += widths[i] + space;
    }
    // the one that is open is in the middle if they don't all fit
    const float shown = right - left, scroll = total <= shown ? 0 : ImFloor(ImClamp(before + widths[g_Tab] / 2 - shown / 2, 0.0f, total - shown));
    float x = left - scroll;
    list->AddRectFilled(ImVec2(left, pos.y), ImVec2(right, pos.y + TabsHeight), CardColor, TabsHeight / 2);
    ImGui::PushClipRect(ImVec2(left, pos.y), ImVec2(right, pos.y + TabsHeight), true);
    int tapped = -1;
    for (int i = 0; i < (int)tabs.size(); i++)
    {
        const bool is_open = i == g_Tab;
        bool has_on = false;
        for (int j = 0; j < (int)trainer.Cheats.size() && !has_on; j++)
            has_on = trainer.Cheats[j].IsOn && GetGroup(trainer, j) == tabs[i];
        if (is_open)
            list->AddRectFilled(ImVec2(x, pos.y), ImVec2(x + widths[i], pos.y + TabsHeight), MainColor, TabsHeight / 2);
        list->AddText(g_TextFont, 15, ImVec2(x + padding, pos.y + 8), is_open ? IM_COL32_WHITE : DimColor, tabs[i].empty() ? "Other" : tabs[i].c_str());
        if (has_on) // some of its cheats
            list->AddCircleFilled(ImVec2(x + widths[i] - 8, pos.y + 11), 2.5f, is_open ? IM_COL32_WHITE : AccentColor, 16);
        // only the part of it that can be seen
        const float from = ImMax(x, left), to = ImMin(x + widths[i], right);
        ImGui::PushID(i);
        if (to - from > 4 && TapArea("tab", ImVec2(from, pos.y - 4), ImVec2(to - from, TabsHeight + 8)))
            tapped = i;
        ImGui::PopID();
        x += widths[i] + space;
    }
    ImGui::PopClipRect();
    if (tapped >= 0)
        ShowTab(tapped, false);
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(Width, TabsHeight));
}

static void DrawTrainer(const TrainerView& trainer, float height)
{
    const float top = ImGui::GetCursorPosY();
    int count = 0;
    for (const CheatView& cheat : trainer.Cheats)
        count += cheat.IsOn;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    char text[32];
    snprintf(text, sizeof(text), "%d / %d on", count, (int)trainer.Cheats.size());
    DrawText(pos, pos.x + Width, g_BoldFont, HeadText, IM_COL32_WHITE, "Cheats");
    DrawText(ImVec2(pos.x + Width - ImCeil(GetTextSize(g_TextFont, 15, text).x) - 2, pos.y + 4), pos.x + Width + 2, g_TextFont, 15, count > 0 ? AccentColor : DimColor, text);
    ImGui::Dummy(ImVec2(Width, HeadText + 6));
    if (trainer.LastCount > 0)
    {
        if (ImGui::Button(((trainer.LastCount == 1 ? "Turn on the last cheat" : "Turn on the last " + std::to_string(trainer.LastCount) + " cheats") + "###last").c_str(), ImVec2(Width, ControlHeight)))
            Trainer_TurnOnLast();
    }
    if (!trainer.From.empty())
        SmallHint(("Made for " + (trainer.Version.empty() ? "build " + trainer.From : "version " + trainer.Version) + ", not for the one you have. They may not work, or close the game.").c_str(), BusyColor);
    const std::vector<std::string> tabs = GetTabs(trainer);
    g_TabCount = tabs.size();
    if (g_TabGeneration != trainer.Generation || g_Tab >= g_TabCount)
    {
        g_TabGeneration = trainer.Generation;
        g_Tab = g_CardPage = 0;
        memset(g_LastCards, 0, sizeof(g_LastCards));
    }
    if (g_TabCount > 1)
        DrawTabs(trainer, tabs);
    ImGui::PushID(g_Tab); // each has its own place in the list
    BeginList("cheats", ImMax(height - (ImGui::GetCursorPosY() - top), 120.0f));
    for (int i = 0; i < (int)trainer.Cheats.size(); i++)
    {
        if (GetGroup(trainer, i) != tabs[g_Tab])
            continue;
        int depth = 0;
        for (int parent = trainer.Cheats[i].Parent; parent >= 0 && depth < 4; parent = trainer.Cheats[parent].Parent)
            depth++;
        DrawCheat(i, trainer.Cheats[i], depth, !trainer.From.empty());
    }
    EndList();
    ImGui::PopID();
}

// which file, if there are several
static void DrawFiles(const std::vector<CheatFile>& files, const std::string& loaded)
{
    if (files.size() < 2)
        return;
    std::string name = loaded;
    for (const CheatFile& file : files)
        if (file.Name == loaded && !file.Title.empty())
            name = file.Title;
    ImGui::SetNextItemWidth(Width);
    if (!ImGui::BeginCombo("##files", name.c_str()))
        return;
    for (int i = 0; i < (int)files.size(); i++)
    {
        ImGui::PushID(i);
        const std::string text = files[i].Title.empty() ? files[i].Name : files[i].Title + "  (" + files[i].Name + ')';
        if (ImGui::Selectable(text.c_str(), files[i].Name == loaded, 0, ImVec2(0, ControlHeight - 8)))
            g_WantedFile = i;
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

static const char* GetOnlineText(OnlineState state)
{
    switch (state)
    {
    case OnlineState::Busy: return "Looking on GitHub...";
    case OnlineState::Missing: return "GitHub has no cheats for this version";
    case OnlineState::Changed: return "Update cheats from GitHub";
    case OnlineState::Same: return "You have the cheats from GitHub";
    default: return "Look for cheats on GitHub";
    }
}

// what is on turns off with the new file
static void PressOnline(OnlineState state)
{
    if (state != OnlineState::Busy)
        (state == OnlineState::Changed ? g_WantsUpdate : g_WantsLook) = true;
}

// in the list of cheats only when there is something to do
static void DrawOnline(const GameInfo& game, bool has_cheats)
{
    if (game.BuildId.empty())
        return;
    const OnlineView view = Online_Get();
    if (has_cheats && view.State != OnlineState::Changed)
        return;
    ImGui::BeginDisabled(view.State == OnlineState::Busy);
    if (MainButton((std::string(GetOnlineText(view.State)) + "###github").c_str(), ImVec2(Width, ControlHeight)))
        PressOnline(view.State);
    ImGui::EndDisabled();
    if (view.State == OnlineState::Failed)
        SmallHint(view.Error.c_str());
    if (has_cheats || view.State != OnlineState::Missing || view.Others.empty())
        return;
    ImGui::Dummy(ImVec2(0, 4));
    DrawText(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos().x + Width, g_BoldFont, HeadText, IM_COL32_WHITE, "For another version or region");
    ImGui::Dummy(ImVec2(Width, HeadText + 2));
    SmallHint("They weren't made for the version you have. They may not work, or close the game. Save first.", BusyColor);
    for (const OtherCheats& other : view.Others)
    {
        const std::string from = other.Version.empty() ? "build " + other.Build : "version " + other.Version;
        ImGui::PushID(other.File.c_str());
        if (ImGui::Button(("Try " + std::to_string(other.Count) + (other.Count == 1 ? " cheat" : " cheats") + " from " + from).c_str(), ImVec2(Width, ControlHeight)))
        {
            mutexLock(&g_Lock);
            g_WantedOther = other.File;
            mutexUnlock(&g_Lock);
        }
        ImGui::PopID();
        if (other.Count < other.All)
            SmallHint(("The other " + std::to_string(other.All - other.Count) + " only work in their own version").c_str());
    }
}

static void DrawUpdate()
{
    const UpdateView view = Online_GetUpdate();
    if (view.State == UpdateState::None || view.State == UpdateState::Same)
        return;
    if (view.State == UpdateState::Unknown)
    {
        if (g_ShowsOptions)
            SmallHint(("Can't look for a new version of TalNX2: " + view.Error).c_str());
        return;
    }
    const bool is_busy = view.State == UpdateState::Busy || view.State == UpdateState::Restarts;
    ImGui::BeginDisabled(is_busy);
    if (MainButton(((is_busy ? "Updating TalNX2..." : "Update TalNX2 to " + view.Version) + "###update").c_str(), ImVec2(Width, ControlHeight)))
        g_WantsVersion = true;
    ImGui::EndDisabled();
    SmallHint(view.State == UpdateState::Failed ? view.Error.c_str() : "The game stays open, but cheats turn off");
}

static void DrawOptions(const GameInfo& game, bool is_other, float height)
{
    BeginList("options", height);
    if (Card("right", "Menu on the right side", "R3 does the same", DimColor, Card_Switch, g_IsRight))
        SwitchSide();
    ImGui::Dummy(ImVec2(0, 0));
    if (Card("auto", "Get cheats from GitHub", "By itself, when a game has none", DimColor, Card_Switch, g_IsOnlineAutomatic))
        g_WantsOnline = !g_IsOnlineAutomatic;
    ImGui::Dummy(ImVec2(0, 0));
    if (Card("helper", "Helper in all games", "Games are ready for cheats when they start", DimColor, Card_Switch, g_IsAutomatic))
        g_WantsAutomatic = !g_IsAutomatic;
    ImGui::Dummy(ImVec2(0, 0));
    if (!game.BuildId.empty())
    {
        const OnlineView view = Online_Get();
        const bool has_error = view.State == OnlineState::Failed;
        if (Card("github", GetOnlineText(view.State), has_error ? view.Error.c_str() : view.State == OnlineState::Changed ? "Cheats that are on turn off" : "", has_error ? ErrorColor : DimColor, Card_Action, false))
            PressOnline(view.State);
        ImGui::Dummy(ImVec2(0, 0));
    }
    if (game.Error == TalError_None && game.Pid != 0)
    {
        if (Card("reload", "Reload cheat files", "After you changed one on the SD card", DimColor, Card_Action, false))
            g_WantsReload = true;
        ImGui::Dummy(ImVec2(0, 0));
    }
    if (is_other)
    {
        if (Card("no other", "Remove the cheats of the other version", "Then you can choose again", DimColor, Card_Action, false))
            g_WantsNoOther = true;
        ImGui::Dummy(ImVec2(0, 0));
    }
    if (game.Pid == 0 && Card("remove", "Remove helper from all games", "", DimColor, Card_Action, false))
        g_WantsRemove = true;
    ImGui::Dummy(ImVec2(0, 0));
    EndList();
}

static void OnOpenMenu()
{
    g_WantsFiles = g_WantsStart = g_WasOpened = true;
    g_ShowsOptions = g_IsSideReady = g_WantsFocus = false;
    g_CardPage = g_Tab;
}

// next to the name in the list of plugins
static const char* OnDescribe()
{
    static char text[32];
    const int count = g_CheatCount;
    if (count > 0)
        snprintf(text, sizeof(text), count == 1 ? "1 cheat on" : "%d cheats on", count);
    else
        snprintf(text, sizeof(text), "%s", Server_GetState().Client.empty() ? AppVersion : "PC connected");
    return text;
}

static OverlayDot OnGetDot() { return g_CheatCount > 0 || !Server_GetState().Client.empty() ? OverlayDot_Good : OverlayDot_None; }

// a paused game doesn't answer, and then they stay on
static void OnStop()
{
    g_WantsStop = true;
    const u64 stop_at = armTicksToNs(armGetSystemTick()) + StopNs;
    while (!g_HasStopped && armTicksToNs(armGetSystemTick()) < stop_at)
        svcSleepThread(10000000);
}

// what the buttons do, at the end of the panel
static constexpr float FooterHeight = 34;
static void DrawFooter()
{
    // b cancels what is being edited first, and deletes on the keyboard. imgui already did that when this runs, so the last
    // picture counts
    static bool was_busy;
    const bool is_free = !was_busy;
    was_busy = IsEditing();
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImVec2 pos(window->Pos.x + PanelPadding, window->Pos.y + window->Size.y - PanelPadding - FooterHeight + 10);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(pos.x, pos.y - 2), ImVec2(pos.x + Width, pos.y - 2 + GetPixelSize()), LineColor);
    static constexpr float key = 22;
    float x = pos.x;
    const float y = pos.y + 10;
    const auto draw = [&](const char* name, const char* text)
    {
        const float start = x;
        x += DrawKey(ImVec2(x, y), key, name) + 6;
        const float width = ImCeil(GetTextSize(g_TextFont, SmallText, text).x);
        DrawText(ImVec2(x, y + 2), x + width + 4, g_TextFont, SmallText, DimColor, text);
        x += width + 18;
        return TapArea(name, ImVec2(start, y - 6), ImVec2(x - start - 8, key + 12));
    };
    if (draw("A", "Choose"))
        ImGui::SetNavCursorVisible(true);
    const bool goes_back = draw("B", "Back"), wants_options = draw("+", g_ShowsOptions ? "Cheats" : "Options");
    if (draw("R3", "Side") || (is_free && ImGui::IsKeyPressed(ImGuiKey_GamepadR3, false) && g_IsSideReady))
        SwitchSide();
    if (is_free && !g_ShowsOptions && g_TabCount > 1)
        if (const int step = ImGui::IsKeyPressed(ImGuiKey_GamepadR1, true) - ImGui::IsKeyPressed(ImGuiKey_GamepadL1, true); step != 0)
            ShowTab(g_Tab + step, true);
    // the menu can open while it's still held
    g_IsSideReady |= !ImGui::IsKeyDown(ImGuiKey_GamepadR3);
    if (wants_options || (is_free && ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)))
    {
        SetOptions(!g_ShowsOptions);
        g_ShowsHighlight = !wants_options; // a finger needs none
    }
    else if (goes_back || (is_free && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false)))
    {
        if (g_ShowsOptions)
            SetOptions(false);
        else
            Overlay_GoBack();
    }
}

static void OnDrawMenu()
{
    g_IsStarted = true;
    mutexLock(&g_Lock);
    const GameInfo game = g_Game;
    const std::string message = g_Message, loaded = g_FileName;
    const std::vector<CheatFile> files = g_Files;
    const int others = g_OtherFiles;
    mutexUnlock(&g_Lock);
    PushTheme();
    if (BeginPanel("TalNX2###TalNX2", g_IsRight, g_BarColor))
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Width);
        const TrainerView trainer = Trainer_Get();
        const bool has_cheats = !trainer.Cheats.empty();
        if (!has_cheats)
            g_TabCount = 0;
        DrawHeader(game, trainer);
        // in the options while cheats work
        if (g_ShowsOptions || !has_cheats || game.Error != TalError_None)
            DrawStatus(game);
        DrawUpdate();
        if (!g_ShowsOptions)
        {
            DrawInstall(game);
            if (game.Error == TalError_None)
                DrawFiles(files, loaded);
            DrawOnline(game, has_cheats);
        }
        if (!message.empty())
            SmallHint(message.c_str(), BusyColor);
        const float height = ImGui::GetWindowHeight() - PanelPadding - FooterHeight - ImGui::GetCursorPosY();
        if (g_ShowsOptions)
            DrawOptions(game, !trainer.From.empty(), height);
        else if (has_cheats)
            DrawTrainer(trainer, height);
        else if (game.Pid == 0)
            SmallHint("Start a game, then open this menu again.");
        else if (game.Error == TalError_None && Online_Get().Others.empty())
        {
            ImGui::TextUnformatted("No cheats for this version of the game");
            SmallHint((std::string("Get them from GitHub, send them from the PC, or put .tnx files into ") + CheatFolder + " on the SD card.").c_str());
            if (others > 0)
                SmallHint(others == 1 ? "1 file there is for another game or version." : (std::to_string(others) + " files there are for other games or versions.").c_str());
        }
        EndPage();
        ImGui::PopTextWrapPos();
        DrawFooter();
    }
    ImGui::End();
    PopTheme();
}

int main()
{
    static Thread thread;
    Result rc = threadCreate(&thread, WorkThread, nullptr, nullptr, 0x10000, 0x2C, -2);
    if (R_SUCCEEDED(rc))
        rc = threadStart(&thread);
    if (R_FAILED(rc))
        return rc;
    OverlayInfo info = {};
    info.Name = "talnx2";
    info.Title = "TalNX2";
    info.OnDrawMenu = OnDrawMenu;
    info.OnOpenMenu = OnOpenMenu;
    info.OnStop = OnStop;
    info.OnDescribe = OnDescribe;
    info.OnGetDot = OnGetDot;
    // "Plugin details" in nx2-imgui 0.11.0
    info.Version = AppVersion;
    info.Author = "Talixme";
    info.Repository = "github.com/Talixme/TalNX2";
    const Result result = Overlay_Run(info);
    if (R_FAILED(result))
        return result;
    // the server's threads still run, so this skips the destructors of what they use
    svcExitProcess();
}
