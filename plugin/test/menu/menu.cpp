// draws the console's menu on the pc, and taps it
#include "../../../../tests/check.h"
#include <switch.h>
[[noreturn]] void svcExitProcess();
#define main RunPlugin
#include "../../main.cpp"
#undef main
#include "raster.h"
#include "ui.h"
#include <vector>
static u64 g_Ns = 1000000000;
u64 armGetSystemTick() { return g_Ns; }
u64 armTicksToNs(u64 t) { return t; }
void svcSleepThread(s64) {}
[[noreturn]] void svcExitProcess() { abort(); }
static int g_Closed;
void Overlay_CloseMenu() { g_Closed++; }
Result threadCreate(Thread*, ThreadFunc, void*, void*, size_t, int, int) { return 0; }
Result threadStart(Thread*) { return 0; }
void Overlay_Log(const char*, ...) {}
bool Overlay_OpenSdCard() { return true; }
Result Overlay_Run(const OverlayInfo&) { return 0; }
Result Server_Start() { return 0; }
ServerState Server_GetState() { return { "192.168.1.60", "192.168.1.20", "" }; }
GameInfo Engine_GetInfo() { return {}; }
u32 Engine_Run(Command&) { return 0; }
bool Install_IsAdded(u64) { return false; }
std::string Install_Add(u64) { return ""; }
std::string Install_AddToFlow(u64*) { return ""; }
const char CheatFolder[] = "/talnx2/cheats";
std::vector<CheatFile> Files_FindCheats(const std::string&, int*) { return {}; }
void Files_Tidy() {}
std::string Files_GetBuild(const std::string&) { return ""; }
std::string Files_GetField(const std::string&, const std::string&) { return ""; }
bool Files_Read(const std::string&, std::string*) { return false; }
u64 Install_FindTitle(const GameInfo& game, std::string*) { return game.ProgramId; }
std::string Files_Save(const std::string&, const std::string&, bool) { return ""; }
void Trainer_SetLast(const std::string&, const std::string&) {}
bool Trainer_TakeLast(std::string*, std::string*) { return false; }
static int g_Last;
void Trainer_TurnOnLast() { g_Last++; }
std::string FormatValue(u32, u64 bits) { return std::to_string((s32)bits); }
int Install_RemoveAll() { return 0; }
const char* GetErrorText(u32) { return "The helper isn't in this game"; }
void Scan_End() {}
static OnlineView g_Online;
OnlineView Online_Get() { return g_Online; }
bool Online_Start(const std::string&, bool) { return true; }
bool Online_TakeFile(std::string*) { return false; }
void Online_Reset() {}
static UpdateView g_New;
UpdateView Online_GetUpdate() { return g_New; }
bool Online_StartUpdate(bool) { return true; }
bool Online_IsAutomatic() { return true; }
void Online_SetAutomatic(bool) {}
static TrainerView g_View;
static int g_Set;
TrainerView Trainer_Get() { return g_View; }
std::string Trainer_Load(const std::string&) { return ""; }
void Trainer_Unload() {}
void Trainer_Forget() {}
bool Trainer_Update() { return false; }
bool Trainer_SetOn(u32 i, bool on) { g_View.Cheats[i].IsOn = on; g_Set++; return true; }
bool Trainer_SetValue(u32 i, u32 v, u64 bits) { g_View.Cheats[i].Values[v].Bits = bits; g_Set++; return true; }
double ToDouble(u32 type, u64 bits) { float f; memcpy(&f, &bits, 4); return type == TalType_F32 ? f : (double)(s32)bits; }
u64 FromDouble(u32, double d) { float f = d; u64 b = 0; memcpy(&b, &f, 4); return b; }
static std::vector<u32> g_Pixels(1280 * 720);
static void Frames(int n, const InputState& in = {})
{
    while (n-- > 0)
    {
        g_Ns += 50000000;
        Ui_Draw(in, { .Width = 1280, .Height = 720 }, OnDrawMenu);
        const RasterScene scene = Raster_GetScene(ImGui::GetDrawData());
        static RasterContent before, after;
        before = {};
        std::fill(g_Pixels.begin(), g_Pixels.end(), 0xFF305030);
        const RasterTarget target = { 1280, 720 };
        Raster_GetContent(target, scene, &after);
        std::vector<u32> layer(1280 * 720);
        Raster_DrawStrip(target, scene, Raster_FindChanges(target, before, after), layer.data(), 0, 720);
        for (size_t i = 0; i < layer.size(); i++)
        {
            const u32 a = layer[i] >> 24;
            u32 out = 0xFF000000;
            for (int s = 0; s < 24; s += 8)
                out |= (((layer[i] >> s & 255) * a + (g_Pixels[i] >> s & 255) * (255 - a)) / 255) << s;
            g_Pixels[i] = out;
        }
    }
}
static void Tap(float x, float y) { Frames(3, { .Touching = true, .TouchX = x, .TouchY = y }); Frames(4); }
static void Save(const char* path)
{
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6 1280 720 255\n");
    for (const u32 p : g_Pixels)
        fwrite(&p, 1, 3, f);
    fclose(f);
}
int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    Ui_Init();
    g_Game.Pid = 1; g_Game.ProgramId = 0x0400486024dec000; g_Game.BuildId = "E0F3CCFAF50065AE"; g_Game.Error = TalError_NoHelper;
    Frames(4); Save("/tmp/tal/shots/c1.ppm");
    const float first = 24 + 16 + 24 + 12 - 8 + RowHeight * 2 + 6 + ControlHeight / 2; // the first button below the two rows
    Tap(300, first); Check(g_WantsInstall, "install button");
    g_Game.Error = 0;
    g_View.Title = "Test Game"; g_View.Author = "Talixme";
    const auto add = [](const char* name, const char* group, int parent, const char* note) -> CheatView& { g_View.Cheats.push_back({ name, group, note, "", parent, false, false, false, {} }); return g_View.Cheats.back(); };
    add("Inf HP", "Player", -1, "Hits still land").Values.push_back({ "Minimum", TalType_S32, 100, 1, 999 });
    add("God Mode", "Player", -1, "");
    add("Speed", "Player", -1, "").Values.push_back({ "Multiplier", TalType_F32, FromDouble(0, 1.5), 0.5, 5 });
    add("Weapons", "Combat", -1, "");
    add("Inf Ammo", "Combat", 3, "");
    add("One Hit Kill", "Combat", 3, "").Error = "Pattern not found in this version";
    g_View.Cheats[0].IsOn = g_View.Cheats[3].IsOn = g_View.Cheats[4].IsOn = true;
    Frames(4); Save("/tmp/tal/shots/c2.ppm");
    ImGuiWindow* list = nullptr;
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        if (strstr(w->Name, "/cheats_") != nullptr) list = w;
    Check(list != nullptr, "list");
    const float x = list->Pos.x, y = list->Pos.y;
    printf("list %g %g %g %g\n", x, y, list->Size.x, list->Size.y);
    Tap(x + 100, y + RowHeight * 2.5f + ValueHeight); Check(g_View.Cheats[1].IsOn, "second cheat is on");
    Tap(x + Width - 20, y + RowHeight * 2 + ControlHeight / 2); Check(g_View.Cheats[0].Values[0].Bits == 101, "plus");
    Tap(x + Width - 20, y + RowHeight * 4 + ValueHeight + ControlHeight / 2); Check(ToDouble(TalType_F32, g_View.Cheats[2].Values[0].Bits) > 1.55, "float plus");
    Tap(x + Width - 20, y + RowHeight * 3.5f); Check(ToDouble(TalType_F32, g_View.Cheats[2].Values[0].Bits) > 1.55, "float plus"); ImGui::SetScrollY(list, 0); Frames(4);
    Frames(3, { .Buttons = HidNpadButton_Down }); Frames(3); Frames(2, { .Buttons = HidNpadButton_A }); Frames(3);
    Save("/tmp/tal/shots/c3.ppm");
    g_Files = { { "E0F3CCFAF50065AE.tnx", "Test Game" }, { "other.tnx", "Test Game Online" } }; g_FileName = g_Files[0].Name;
    Frames(4); Save("/tmp/tal/shots/c5.ppm");
    Tap(300, first); Save("/tmp/tal/shots/c6.ppm"); Tap(300, first + 16 + 8 + ControlHeight * 1.5f + 12); Check(g_WantedFile == 1, "second file");
    g_View = {}; g_Files.clear(); g_OtherFiles = 2; Frames(4); Save("/tmp/tal/shots/c7.ppm");
    g_Game = {}; g_View = {}; Frames(4); Save("/tmp/tal/shots/c4.ppm");
    const auto press = [](u64 button) { Frames(2, { .Buttons = button }); Frames(3); };
    g_Closed = 0; press(HidNpadButton_A); Check(g_Closed <= 1, "a");
    g_Closed = 0; press(HidNpadButton_B); Check(g_Closed == 1, "b closes the menu, once");
    g_Game.Pid = 1; g_Game.Error = 0;
    g_View.Cheats.push_back({ "Inf HP", "", "", "", -1, false, false, false, {} }); g_View.Cheats[0].Values.push_back({ "Minimum", TalType_S32, 100, 1, 999 });
    Frames(4);
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        if (strstr(w->Name, "/cheats_") != nullptr) list = w;
    Tap(list->Pos.x + Width - ValueWidth + 60, list->Pos.y + RowHeight + ControlHeight / 2);
    Check(ImGui::GetIO().WantTextInput, "the number is edited"); Save("/tmp/tal/shots/c9.ppm");
    g_Closed = 0; press(HidNpadButton_B); Check(g_Closed == 0, "b doesn't close the menu while a number is edited");
    for (int i = 0; i < 6 && ImGui::GetIO().WantTextInput; i++) press(HidNpadButton_Plus);
    Check(!ImGui::GetIO().WantTextInput, "the number is done");
    g_Closed = 0; press(HidNpadButton_B); Check(g_Closed == 1, "and closes it after that");
    g_View = {}; g_IsOnlineAutomatic = true; g_Game.BuildId = "D00E4F399E411D06"; g_Game.ProgramId = g_Title = 0x0400c3f00006e000;
    g_Online.State = OnlineState::Missing; Frames(4); Save("/tmp/tal/shots/g1.ppm");
    const auto find = []() { ImGuiWindow* w = ImGui::FindWindowByName("###TalNX2"); return ImVec2(w->Pos.x, w->Pos.y); };
    printf("window %g %g %g\n", find().x, find().y, ImGui::FindWindowByName("###TalNX2")->Size.y);
    for (int i = 0; i < 12; i++) { g_View.Cheats.push_back({ "Cheat " + std::to_string(i), "", "Something it does", "", -1, false, false, false, {} }); }
    g_View.Title = "Mario Kart World"; g_View.Version = "1.7.0"; g_View.Author = "Talixme"; g_Message = "Something went wrong here";
    g_Files = { { "a.tnx", "Test Game" }, { "b.tnx", "Test Game Online" } }; g_FileName = "a.tnx";
    g_Online.State = OnlineState::Failed; g_Online.Error = "Can't find api.github.com. Is the console online?"; Frames(4); Save("/tmp/tal/shots/g3.ppm");
    printf("largest %g\n", ImGui::FindWindowByName("###TalNX2")->Size.y);
    g_Files.clear(); g_Message.clear(); g_Online.State = OnlineState::Changed; Frames(4); Save("/tmp/tal/shots/g2.ppm");
    printf("normal %g\n", ImGui::FindWindowByName("###TalNX2")->Size.y);
    g_WantsUpdate = g_WantsLook = false;
    const float button = ImGui::FindWindowByName("###TalNX2")->Size.y + 24 - 12 - ControlHeight - 6 - ControlHeight / 2;
    Tap(300, button); Check(g_WantsUpdate && !g_WantsLook, "the update button");
    g_Online.State = OnlineState::Busy; g_WantsUpdate = false; Frames(4); Tap(300, button); Check(!g_WantsUpdate && !g_WantsLook, "nothing while it's busy");
    g_Online.State = OnlineState::Same; g_New = { UpdateState::Newer, "1.8.2", "" }; Frames(4); Save("/tmp/tal/shots/u1.ppm");
    Tap(300, first); Check(g_WantsVersion, "the button for a new version");
    g_WantsVersion = false; g_New.State = UpdateState::Busy; Frames(4); Tap(300, first); Check(!g_WantsVersion, "only once");
    g_New = { UpdateState::Failed, "1.8.2", "Can't find raw.githubusercontent.com. Is the console online?" }; g_Files = { { "a.tnx", "Test Game" }, { "b.tnx", "Test Game Online" } }; g_Message = "Something went wrong here";
    g_Online.State = OnlineState::Failed; Frames(4); Save("/tmp/tal/shots/u2.ppm");
    g_View.LastCount = 5; Frames(4); Save("/tmp/tal/shots/u3.ppm");
    const float largest = ImGui::FindWindowByName("###TalNX2")->Size.y + 24;
    printf("largest with an update %g\n", largest); Check(largest <= 720, "everything fits on the screen");
    // the last cheats, one that changes the save, and names
    g_New = {}; g_Files.clear(); g_Message.clear(); g_Online.State = OnlineState::Same; g_View.LastCount = 5;
    g_View.Cheats[0].ChangesSave = true; g_View.Cheats[0].Name = "Set Lives"; g_View.Cheats[0].Note = "Stays At This Number While On"; g_View.Cheats[1].Name = "Choose Power-Up"; g_View.Cheats[1].Note = "Any Power-Up Gives You This One";
    CheatValue choice = { "Power-Up", TalType_S32, 2, 1, 9 };
    int id = 1;
    for (const char* name : { "Super", "Fire", "Elephant", "Flower", "Drill", "Bubble", "Banana", "Green Shell", "Red Shell", "Star" }) choice.Names.push_back({ (u64)id++, name });
    g_View.Cheats[1].Values = { choice };
    Frames(4); Save("/tmp/tal/shots/n1.ppm");
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (strstr(w->Name, "/cheats_") != nullptr) list = w;
    Tap(300, list->Pos.y - 8 - ControlHeight / 2); Check(g_Last == 1, "the last cheats");
    const float top = list->Pos.y;
    Tap(100, top + RowHeight / 2); Check(!g_View.Cheats[0].IsOn, "asks first"); Save("/tmp/tal/shots/n2.ppm");
    g_Closed = 0; press(HidNpadButton_B); Check(!g_View.Cheats[0].IsOn && g_Closed == 0 && ImGui::GetCurrentContext()->OpenPopupStack.Size == 0, "b says no");
    Tap(100, top + RowHeight / 2); Tap(900, 600); Check(!g_View.Cheats[0].IsOn && ImGui::GetCurrentContext()->OpenPopupStack.Size == 0, "a tap next to it says no");
    Tap(100, top + RowHeight / 2); press(HidNpadButton_A); Check(!g_View.Cheats[0].IsOn, "a after a tap only shows where it is"); press(HidNpadButton_A); Check(!g_View.Cheats[0].IsOn && ImGui::GetCurrentContext()->OpenPopupStack.Size == 0, "a says no at first");
    Tap(100, top + RowHeight / 2);
    { ImGuiWindow* w = ImGui::GetCurrentContext()->OpenPopupStack[0].Window; Tap(w->Pos.x + w->Size.x - 60, w->Pos.y + w->Size.y - 24); }
    Check(g_View.Cheats[0].IsOn, "yes"); Tap(100, top + RowHeight / 2); Check(!g_View.Cheats[0].IsOn, "off without a question");
    Tap(36 + Width - 100, top + RowHeight * 2 + ControlHeight / 2); Save("/tmp/tal/shots/n3.ppm");
    { ImGuiWindow* w = ImGui::GetCurrentContext()->OpenPopupStack[0].Window; Tap(w->Pos.x + 40, w->Pos.y + 8 + ControlHeight * 2.7f + 12); }
    printf("chosen %d\n", (int)g_View.Cheats[1].Values[0].Bits); Check(g_View.Cheats[1].Values[0].Bits == 3, "a name"); Frames(4); Save("/tmp/tal/shots/n4.ppm");
    // many with values, like in most files
    for (int i = 2; i < 12; i++) { g_View.Cheats[i].Values.push_back({ "Multiplier x", TalType_F32, FromDouble(0, 1.5), 0.5, 5 }); g_View.Cheats[i].Name = "Run Speed"; }
    g_View.LastCount = 0; Frames(4); Save("/tmp/tal/shots/v1.ppm"); printf("height %g\n", ImGui::FindWindowByName("###TalNX2")->Size.y); Check(ImGui::FindWindowByName("###TalNX2")->Size.y <= WindowHeight + 1, "the height");
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (strstr(w->Name, "/cheats_") != nullptr) list = w;
    ImGui::SetScrollY(list, list->ScrollMax.y); Frames(4); Save("/tmp/tal/shots/v2.ppm");
    g_New = { UpdateState::Unknown, "", "Can't find api.github.com. Is the console online?" }; Frames(4); Save("/tmp/tal/shots/v3.ppm");
    const float before = ImGui::FindWindowByName("###TalNX2")->Size.y; Frames(5); Check(ImGui::FindWindowByName("###TalNX2")->Size.y == before, "it doesn't move");
    g_View.Cheats.resize(3); g_New = {}; Frames(4); Save("/tmp/tal/shots/v4.ppm");
    // looks again when it opens
    printf("sets %d\n", g_Set);
}
