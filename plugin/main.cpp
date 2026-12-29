// a menu with switches for the cheats of a trainer file, and a server for the program on the pc
#include "engine.h"
#include "files.h"
#include "install.h"
#include "log.h"
#include "nx2-imgui/overlay.h"
#include "online.h"
#include "scan.h"
#include "server.h"
#include "theme.h"
#include "trainer.h"
#include <atomic>
#include <math.h>
#include <stdio.h>
#include <string.h>

extern "C" { size_t __nx_heap_size = 0xA00000; }

extern const char AppVersion[] = "1.10.1";
static constexpr float Width = 520, ValueWidth = 240, Indent = 24, ValueHeight = 36, WindowHeight = 640; // the list gets what the rest leaves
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
static std::atomic<int> g_WantedFile = -1;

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
        if (const std::string build = g_Game.BuildId; !build.empty() && ((looks_cheats && (is_online || was_asked)) || updates))
        {
            if (Online_Start(build, updates))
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

static void DrawStatus(const GameInfo& game)
{
    const ServerState server = Server_GetState();
    std::string name, text;
    ImU32 color = DimColor;
    if (!server.Error.empty())
    {
        name = "No connection for the PC";
        text = server.Error;
        color = ErrorColor;
    }
    else if (server.Address.empty())
    {
        name = "No network";
        text = "Connect the console to your network to use the PC program";
        color = BusyColor;
    }
    else
    {
        name = server.Address + ':' + std::to_string(ServerPort);
        text = server.Client.empty() ? "Waiting for the PC program" : "PC connected: " + server.Client;
        color = server.Client.empty() ? DimColor : GoodColor;
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (RowHeight - ControlHeight) / 2);
    const ImVec2 start = ImGui::GetCursorPos();
    DrawRowText(ImGui::GetCursorScreenPos(), 0, 0, Width, color, name.c_str(), text.c_str());
    EndRow(start);
    const ImVec2 second = ImGui::GetCursorPos();
    char title[64];
    if (game.Pid == 0)
        snprintf(title, sizeof(title), "No game is running");
    else
        snprintf(title, sizeof(title), "%016lX  %s", (unsigned long)g_Title, game.BuildId.c_str());
    const bool is_ready = game.Error == TalError_None;
    DrawRowText(ImGui::GetCursorScreenPos(), Width, 0, Width, is_ready ? GoodColor : game.Pid == 0 ? DimColor : BusyColor, title,
        game.Pid == 0 ? "" : is_ready ? "Helper is running" : GetErrorText(game.Error));
    EndRow(second);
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

static void DrawValue(u32 cheat, u32 index, const CheatValue& value, float indent)
{
    const ImVec2 start = ImGui::GetCursorPos();
    ImGui::PushID(index);
    ImGui::SetCursorPos(ImVec2(start.x + indent, start.y));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", value.Name.c_str());
    ImGui::SetCursorPos(ImVec2(start.x + Width - ValueWidth, start.y));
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
                if (ImGui::Selectable(name.Name.c_str(), is_chosen, 0, ImVec2(0, ControlHeight)))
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
    ImGui::SetCursorPos(ImVec2(start.x, start.y + ValueHeight));
    ImGui::Dummy(ImVec2(0, 0));
}

// a tap next to it or b says no
static void DrawSaveQuestion(u32 index, const CheatView& cheat)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ImFloor(screen.x / 2), ImFloor(screen.y / 2)), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Gap, 6)); // a list has none
    if (ImGui::BeginPopup("save", ImGuiWindowFlags_AlwaysAutoResize))
    {
        const float width = 400;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextUnformatted(cheat.Name.c_str());
        ImGui::TextColored(ImColor(BusyColor), "This changes your save for good. Turning it off doesn't undo it. Make a copy of your save first.");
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

static void DrawCheat(u32 index, const CheatView& cheat, int depth)
{
    const ImVec2 start = ImGui::GetCursorPos(), screen = ImGui::GetCursorScreenPos();
    const float indent = depth * Indent;
    ImGui::PushID(index);
    if (RowButton(ImVec2(Width, RowHeight), true))
    {
        if (cheat.ChangesSave && !cheat.IsOn)
            ImGui::OpenPopup("save");
        else
            Trainer_SetOn(index, !cheat.IsOn);
    }
    DragList();
    DrawSaveQuestion(index, cheat);
    const bool has_error = !cheat.Error.empty();
    const std::string note = cheat.ChangesSave ? "Changes your save" + (cheat.Note.empty() ? "" : ". " + cheat.Note) : cheat.Note;
    DrawRowText(screen, Width, indent, Width - ControlHeight - Gap, has_error ? ErrorColor : cheat.ChangesSave ? BusyColor : DimColor, cheat.Name.c_str(), has_error ? cheat.Error.c_str() : note.c_str());
    const ImVec2 box(screen.x + Width - ControlHeight, screen.y + (RowHeight - ControlHeight) / 2);
    ImGui::RenderFrame(box, ImVec2(box.x + ControlHeight, box.y + ControlHeight), ImGui::GetColorU32(cheat.IsOn ? ImGuiCol_CheckboxSelectedBg : ImGuiCol_FrameBg), true, ImGui::GetStyle().FrameRounding);
    if (cheat.IsOn)
        ImGui::RenderCheckMark(ImGui::GetWindowDrawList(), ImVec2(box.x + 8, box.y + 8), ImGui::GetColorU32(ImGuiCol_CheckMark), ControlHeight - 16);
    EndRow(start);
    for (u32 i = 0; i < cheat.Values.size(); i++)
        DrawValue(index, i, cheat.Values[i], indent + Indent);
    ImGui::PopID();
}

static void DrawTrainer(const TrainerView& trainer)
{
    // the list needs its height before it's drawn
    float rows = 0;
    std::string group;
    for (const CheatView& cheat : trainer.Cheats)
    {
        rows += 1 + cheat.Values.size() * ValueHeight / RowHeight + (cheat.Parent < 0 && cheat.Group != group && !cheat.Group.empty());
        if (cheat.Parent < 0)
            group = cheat.Group;
    }
    ImGui::TextUnformatted(trainer.Title.empty() ? "Cheats" : trainer.Title.c_str());
    if (!trainer.Version.empty())
    {
        ImGui::SameLine();
        ImGui::TextUnformatted(trainer.Version.c_str());
    }
    if (!trainer.Author.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("by %s", trainer.Author.c_str());
    }
    if (trainer.LastCount > 0)
    {
        if (ImGui::Button(((trainer.LastCount == 1 ? "Turn on the last cheat" : "Turn on the last " + std::to_string(trainer.LastCount) + " cheats") + "###last").c_str(), ImVec2(Width, ControlHeight)))
            Trainer_TurnOnLast();
    }
    if (!trainer.Cheats.back().Values.empty())
        rows += ((RowHeight - ControlHeight) / 2 - (ValueHeight - ControlHeight)) / RowHeight; // BeginList takes away what is below the button of a row
    // what else is in the window changes, and the list gets the rest. from the picture before
    static float list_height = 0;
    const float others = ImGui::GetWindowHeight() - list_height, shown_rows = ImClamp((WindowHeight - others) / RowHeight, 3.0f, 12.0f);
    BeginList("cheats", Width + GetScrollbarSpace(rows, shown_rows), rows, shown_rows);
    list_height = ImGui::GetWindowHeight();
    group.clear();
    for (u32 i = 0; i < trainer.Cheats.size(); i++)
    {
        const CheatView& cheat = trainer.Cheats[i];
        if (cheat.Parent < 0 && cheat.Group != group)
        {
            group = cheat.Group;
            if (!group.empty())
            {
                const ImVec2 start = ImGui::GetCursorPos();
                ImGui::SetCursorPosY(start.y + RowHeight - ImGui::GetFontSize() - 6);
                ImGui::TextColored(ImColor(BusyColor), "%s", group.c_str());
                EndRow(start);
            }
        }
        int depth = 0;
        for (int parent = cheat.Parent; parent >= 0 && depth < 4; parent = trainer.Cheats[parent].Parent)
            depth++;
        DrawCheat(i, cheat, depth);
    }
    EndList();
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
        if (ImGui::Selectable(text.c_str(), files[i].Name == loaded, 0, ImVec2(0, ControlHeight)))
            g_WantedFile = i;
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

static void DrawOnline(const GameInfo& game)
{
    if (game.BuildId.empty())
        return;
    const OnlineView view = Online_Get();
    const char* text = "Look for cheats on GitHub";
    switch (view.State)
    {
    case OnlineState::None: case OnlineState::Failed: break;
    case OnlineState::Busy: text = "Looking on GitHub..."; break;
    case OnlineState::Missing: text = "GitHub has no cheats for this version"; break;
    case OnlineState::Changed: text = "Update cheats from GitHub"; break;
    case OnlineState::Same: text = "You have the cheats from GitHub"; break;
    }
    ImGui::BeginDisabled(view.State == OnlineState::Busy);
    // what is on turns off with the new file
    if (ImGui::Button((std::string(text) + "###github").c_str(), ImVec2(Width, ControlHeight)))
        (view.State == OnlineState::Changed ? g_WantsUpdate : g_WantsLook) = true;
    ImGui::EndDisabled();
    if (view.State == OnlineState::Failed)
        ImGui::TextDisabled("%s", view.Error.c_str());
}

static void DrawUpdate()
{
    const UpdateView view = Online_GetUpdate();
    if (view.State == UpdateState::None || view.State == UpdateState::Same)
        return;
    if (view.State == UpdateState::Unknown)
        return SmallHint(("Can't look for a new version of TalNX2: " + view.Error).c_str());
    const bool is_busy = view.State == UpdateState::Busy || view.State == UpdateState::Restarts;
    ImGui::BeginDisabled(is_busy);
    if (MainButton(((is_busy ? "Updating TalNX2..." : "Update TalNX2 to " + view.Version) + "###update").c_str(), ImVec2(Width, ControlHeight)))
        g_WantsVersion = true;
    ImGui::EndDisabled();
    SmallHint(view.State == UpdateState::Failed ? view.Error.c_str() : "The game stays open, but cheats turn off");
}

static void OnOpenMenu() { g_WantsFiles = g_WantsStart = g_WasOpened = true; }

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

// b cancels what is being edited first, and deletes on the keyboard. imgui already did that when this runs, so the last
// picture counts
static void DrawClose(float width)
{
    static bool was_busy;
    const bool is_pressed = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) && !was_busy;
    was_busy = ImGui::IsAnyItemActive() || ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
    static constexpr ImWchar icon = 0xE0E1; // b
    if (IconButton("Back", width, icon) || is_pressed)
        Overlay_GoBack();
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
    ImGui::PushFont(nullptr, NormalText);
    ImGui::SetNextWindowPos(ImVec2(24, 24), ImGuiCond_Once);
    if (BeginWindow((std::string("TalNX2 ") + AppVersion + "###TalNX2").c_str()))
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Width);
        DrawStatus(game);
        DrawInstall(game);
        DrawUpdate();
        const TrainerView trainer = Trainer_Get();
        if (game.Error == TalError_None)
            DrawFiles(files, loaded);
        if (!trainer.Cheats.empty())
            DrawTrainer(trainer);
        else if (game.Error == TalError_None)
        {
            ImGui::TextUnformatted("No cheats for this version of the game");
            ImGui::TextDisabled("Get them from GitHub, send them from the PC, or put .tnx files into %s on the SD card.", CheatFolder);
            if (others > 0)
                ImGui::TextDisabled(others == 1 ? "1 file there is for another game or version." : "%d files there are for other games or versions.", others);
        }
        const bool is_ready = game.Error == TalError_None;
        const float half = (Width - Gap) / 2;
        if (is_ready && ImGui::Button("Reload cheat files", ImVec2(half, ControlHeight)))
            g_WantsReload = true;
        if (is_ready)
            ImGui::SameLine(0, Gap);
        DrawClose(is_ready ? half : Width);
        DrawOnline(game);
        if (!message.empty())
            ImGui::TextUnformatted(message.c_str());
        if (bool is_automatic = g_IsOnlineAutomatic; ImGui::Checkbox("Auto-get from GitHub", &is_automatic))
            g_WantsOnline = is_automatic;
        ImGui::SameLine(ImGui::GetStyle().WindowPadding.x + half + Gap);
        if (bool is_automatic = g_IsAutomatic; ImGui::Checkbox("Helper in all games", &is_automatic))
            g_WantsAutomatic = is_automatic;
        if (game.Pid == 0 && ImGui::Button("Remove helper from all games", ImVec2(Width, ControlHeight)))
            g_WantsRemove = true;
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopFont();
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
