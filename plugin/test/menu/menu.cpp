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
void Overlay_GoBack() { g_Closed++; }
Result threadCreate(Thread*, ThreadFunc, void*, void*, size_t, int, int) { return 0; }
Result threadStart(Thread*) { return 0; }
void Overlay_Log(const char*, ...) {}
bool Overlay_OpenSdCard() { return true; }
Result Overlay_Run(const OverlayInfo&) { return 0; }
Result Server_Start() { return 0; }
ServerState Server_GetState() { return { "192.168.1.60", "192.168.1.20", "" }; }
GameInfo Engine_GetInfo() { return {}; }
u32 Engine_Run(Command&) { return 0; }
#include "../../icon.cpp"
std::string Files_Delete(const std::string&) { return ""; }
std::string Remote_GetName(u64, std::string*) { return ""; }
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
bool Online_Start(const std::string&, bool, u64, const std::string&, const std::string&) { return true; }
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
// in the size of the screen, on a picture if there is one: raw 1920x1080 rgba
static constexpr int PixelWidth = 1920, PixelHeight = 1080;
static std::vector<u32> g_Pixels(PixelWidth * PixelHeight), g_Back(PixelWidth * PixelHeight, 0xFF305030);
static void Frames(int n, const InputState& in = {})
{
    while (n-- > 0)
    {
        g_Ns += 50000000;
        Ui_Draw(in, { .Width = PixelWidth, .Height = PixelHeight }, OnDrawMenu);
        const RasterScene scene = Raster_GetScene(ImGui::GetDrawData());
        static const bool is_fast = getenv("FAST") != nullptr; // for slow checks of the memory
        if (is_fast)
            continue;
        static RasterContent before, after;
        before = {};
        const RasterTarget target = { PixelWidth, PixelHeight };
        Raster_GetContent(target, scene, &after);
        std::vector<u32> layer(PixelWidth * PixelHeight);
        Raster_DrawStrip(target, scene, Raster_FindChanges(target, before, after), layer.data(), 0, PixelHeight);
        for (size_t i = 0; i < layer.size(); i++)
        {
            const u32 a = layer[i] >> 24;
            u32 out = 0xFF000000;
            for (int s = 0; s < 24; s += 8)
                out |= ((layer[i] >> s & 255) * a + (g_Back[i] >> s & 255) * (255 - a)) / 255 << s;
            g_Pixels[i] = out;
        }
    }
}
static void Tap(float x, float y) { Frames(3, { .Touching = true, .TouchX = x, .TouchY = y }); Frames(4); }
static void Press(u64 button) { Frames(2, { .Buttons = button }); Frames(3); }
static void Save(const char* name)
{
    FILE* f = fopen((std::string("/tmp/tal/shots/") + name + ".ppm").c_str(), "wb");
    fprintf(f, "P6 %d %d 255\n", PixelWidth, PixelHeight);
    for (const u32 p : g_Pixels)
        fwrite(&p, 1, 3, f);
    fclose(f);
}
static ImGuiWindow* FindList(const char* name)
{
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        if (w->WasActive && strstr(w->Name, name) != nullptr)
            return w;
    return nullptr;
}
static ImGuiWindow* Panel() { return ImGui::FindWindowByName("###TalNX2"); }
static bool HasPopup() { return ImGui::GetCurrentContext()->OpenPopupStack.Size > 0; }
static CheatView& Add(const char* name, const char* group, int parent, const char* note, bool is_on = false)
{
    g_View.Cheats.push_back({ name, group, note, "", parent, is_on, false, false, {} });
    return g_View.Cheats.back();
}
static constexpr float Row = 46, Note = 17; // the height of a card, and what a note adds
int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (FILE* f = fopen("/tmp/tal/back.raw", "rb"); f != nullptr)
    {
        fread(g_Back.data(), 4, g_Back.size(), f);
        fclose(f);
    }
    Ui_Init();
    // the console's fonts are there before the menu opens. any will do
    for (int i = 0; i < (int)IM_COUNTOF(SystemFonts); i++)
    {
        static std::vector<std::vector<char>> data(IM_COUNTOF(SystemFonts));
        FILE* font = fopen(i % 2 == 0 ? "/tmp/tal/font1.ttf" : "/tmp/tal/font2.ttf", "rb");
        Check(font != nullptr, "a font for the test");
        data[i].resize(4000000);
        data[i].resize(fread(data[i].data(), 1, data[i].size(), font));
        data[i].shrink_to_fit();
        fclose(font);
        Ui_AddSystemFont(SystemFonts[i], data[i].data(), data[i].size());
    }
    // nothing runs
    OnOpenMenu(); Frames(4); Save("a1");
    Check(Panel()->Pos.x == 1280 - PanelMargin - PanelWidth, "at the right first");
    g_Closed = 0; Press(HidNpadButton_B); Check(g_Closed == 1, "b goes back, once");
    // a game without the helper
    g_Game.Pid = 1; g_Game.ProgramId = g_Title = 0x0400486024dec000; g_Game.BuildId = "E0F3CCFAF50065AE"; g_Game.Error = TalError_NoHelper;
    Frames(4); Save("a2");
    const float left = Panel()->Pos.x + PanelPadding, below = Panel()->Pos.y + BarHeight + BarGap + 14 + 28 + ControlHeight / 2, first = below + 2 * 18 + 4 + 4 + 8;
    Tap(left + 200, first); Check(g_WantsInstall, "install button");
    // cheats
    g_Game.Error = 0;
    g_View.Title = "Test Game"; g_View.Author = "Talixme"; g_View.Version = "1.4.0";
    Add("Inf HP", "Player", -1, "Hits still land", true).Values.push_back({ "Minimum", TalType_S32, 100, 1, 999 });
    Add("God Mode", "Player", -1, "");
    Add("Speed", "Player", -1, "").Values.push_back({ "Multiplier", TalType_F32, FromDouble(0, 1.5), 0.5, 5 });
    Add("Weapons", "Combat", -1, "", true);
    Add("Inf Ammo", "Combat", 3, "", true);
    Add("One Hit Kill", "Combat", 3, "").Error = "Pattern not found in this version";
    Add("Freeze Time", "World", -1, "A long text that doesn't fit into one line of the menu, so it goes on in the next one and nothing of it is missing");
    g_BarColor = Icon_DefaultColor; Frames(4); Save("b1");
    ImGuiWindow* list = FindList("/cheats_");
    Check(list != nullptr, "list");
    const float x = list->Pos.x, y = list->Pos.y, right = x + ListWidth - 24, tabs = y - 8 - TabsHeight / 2;
    const float second = y + Row + Note + ValueHeight + CardGap;
    Tap(x + 100, second + 20); Check(g_View.Cheats[1].IsOn, "second cheat is on");
    Tap(right, y + Row + Note + ControlHeight / 2); Check(g_View.Cheats[0].Values[0].Bits == 101, "plus");
    Tap(right, second + Row * 2 + CardGap + ControlHeight / 2); Check(ToDouble(TalType_F32, g_View.Cheats[2].Values[0].Bits) > 1.55, "float plus");
    // the controller
    for (int i = 0; i < 5; i++) Press(HidNpadButton_Up);
    const bool was_on = g_View.Cheats[0].IsOn;
    Save("b2"); Press(HidNpadButton_A); Check(g_View.Cheats[0].IsOn != was_on, "a on the first cheat");
    // tabs
    Press(HidNpadButton_R); Check(g_Tab == 1, "r goes to the next tab"); Save("t1");
    Press(HidNpadButton_A); Check(!g_View.Cheats[3].IsOn, "its first cheat has the highlight"); Press(HidNpadButton_Down); Press(HidNpadButton_Down); Save("t2");
    Press(HidNpadButton_R); Press(HidNpadButton_R); Check(g_Tab == 0, "and around"); Press(HidNpadButton_L); Check(g_Tab == 2, "l goes back"); Save("t3");
    Press(HidNpadButton_L); Press(HidNpadButton_A); Check(g_View.Cheats[5].IsOn, "each tab keeps its place");
    Press(HidNpadButton_L); Check(g_Tab == 0, "the first tab");
    Tap(left + 32 + GetTextSize(g_TextFont, 15, "Player").x + 26 + 4 + 20, tabs); Check(g_Tab == 1, "a tap on a tab");
    Tap(left + 10, tabs); Check(g_Tab == 0, "a tap on l");
    // the side
    Press(HidNpadButton_StickR); Check(Panel()->Pos.x == PanelMargin, "r3 goes to the left"); Check(g_SavesSide, "and it's kept"); Save("b4");
    Tap(PanelMargin + PanelWidth - PanelPadding - 20, PanelMargin + PanelPadding + 14); Check(g_IsRight, "a tap goes to the right");
    Frames(2, { .Buttons = HidNpadButton_StickR }); OnOpenMenu(); const bool side = g_IsRight; Frames(3, { .Buttons = HidNpadButton_StickR }); Frames(2); Check(g_IsRight == side, "not when it was held before the menu opened");
    if (!g_IsRight) Press(HidNpadButton_StickR);
    Check(g_IsRight, "back at the right");
    // options
    Press(HidNpadButton_Plus); Check(g_ShowsOptions, "plus shows the options"); Save("c1"); Check(ImGui::GetCurrentContext()->NavCursorVisible && g_LastCards[Page_Options] != 0, "with a highlight");
    g_WantsReload = g_WantsLook = false; g_IsOnlineAutomatic = true;
    list = FindList("/options_"); Check(list != nullptr, "options");
    const float option = Row + Note + CardGap;
    Press(HidNpadButton_Down); Save("c2"); Press(HidNpadButton_Up); Press(HidNpadButton_Down); Save("c3"); Press(HidNpadButton_A); printf("online %d automatic %d side %d\n", (int)g_WantsOnline, (int)g_WantsAutomatic, (int)g_IsRight);
    Check(g_WantsOnline == 0 || g_WantsAutomatic >= 0 || !g_IsRight, "the controller reaches the options"); g_IsRight = true;
    Press(HidNpadButton_B); Press(HidNpadButton_Down); Save("c4"); Press(HidNpadButton_Plus); Save("c5"); g_WantsOnline = -1; Press(HidNpadButton_A); Check(g_WantsOnline >= 0, "the same option still has the highlight"); Frames(3);
    Tap(x + 100, list->Pos.y + option * 1.4f); Check(g_WantsOnline == 0, "from github or not");
    Tap(x + 100, list->Pos.y + option * 3 + 20); Check(g_WantsLook, "look on github");
    Tap(x + 100, list->Pos.y + option * 3 + Row + CardGap + 20); Check(g_WantsReload, "reload");
    g_Closed = 0; Press(HidNpadButton_B); Check(!g_ShowsOptions && g_Closed == 0, "b goes back to the cheats"); Press(HidNpadButton_B); Check(g_Closed == 1, "and then closes");
    // a number
    list = FindList("/cheats_"); ImGui::SetScrollY(list, 0); Frames(3);
    Tap(right - ValueWidth + 40, y + Row + Note + ControlHeight / 2);
    Check(ImGui::GetIO().WantTextInput, "the number is edited"); Save("d1");
    g_Closed = 0; Press(HidNpadButton_B); Check(g_Closed == 0, "b doesn't close the menu while a number is edited");
    for (int i = 0; i < 6 && ImGui::GetIO().WantTextInput; i++) Press(HidNpadButton_Plus);
    Check(!ImGui::GetIO().WantTextInput && !g_ShowsOptions, "the number is done, and plus didn't show the options");
    g_Closed = 0; Press(HidNpadButton_B); Check(g_Closed == 1, "and closes it after that");
    // several files
    g_Files = { { "a.tnx", "Test Game" }, { "b.tnx", "Test Game Online" } }; g_FileName = "a.tnx";
    Frames(4); Tap(left + 100, below); Save("d2"); Check(HasPopup(), "files");
    { ImGuiWindow* w = ImGui::GetCurrentContext()->OpenPopupStack[0].Window; Tap(w->Pos.x + 60, w->Pos.y + w->Size.y - 34); } Check(g_WantedFile == 1, "second file");
    // all at once
    g_New = { UpdateState::Failed, "1.8.2", "Can't find raw.githubusercontent.com. Is the console online?" }; g_Message = "Something went wrong here"; g_View.LastCount = 5;
    g_Online.State = OnlineState::Changed; Frames(4); Save("e1");
    g_WantsVersion = false; Tap(left + 100, below); Check(g_WantsVersion, "a new version");
    list = FindList("/cheats_"); Check(list->Pos.y + list->Size.y <= Panel()->Pos.y + Panel()->Size.y - FooterHeight, "the list ends above the buttons");
    Tap(left + 100, list->Pos.y - 8 - TabsHeight - 8 - ControlHeight / 2); Check(g_Last == 1, "the last cheats");
    g_New = {}; g_Files.clear(); g_Message.clear(); g_View.LastCount = 0; g_WantsUpdate = false; Frames(4);
    Tap(left + 100, below); Check(g_WantsUpdate, "the update button");
    // one that changes the save, and names
    g_Online.State = OnlineState::Same; g_View.Cheats.clear(); g_View.Generation++;
    Add("Set Lives", "", -1, "Stays At This Number While On").ChangesSave = true;
    CheatValue choice = { "Power-Up", TalType_S32, 2, 1, 9 };
    int id = 1;
    for (const char* name : { "Super", "Fire", "Elephant", "Flower", "Drill", "Bubble", "Banana", "Green Shell", "Red Shell", "Star" }) choice.Names.push_back({ (u64)id++, name });
    Add("Choose Power-Up", "", -1, "Any Power-Up Gives You This One").Values = { choice };
    Frames(4);
    const float top = FindList("/cheats_")->Pos.y;
    const auto tap = [&]() { Tap(x + 100, top + Row / 2); };
    tap(); Check(!g_View.Cheats[0].IsOn && HasPopup(), "asks first"); Save("f1");
    g_Closed = 0; Press(HidNpadButton_B); Check(!g_View.Cheats[0].IsOn && g_Closed == 0 && !HasPopup(), "b says no");
    tap(); Tap(100, 600); Check(!g_View.Cheats[0].IsOn && !HasPopup(), "a tap next to it says no");
    tap(); Press(HidNpadButton_A); Check(!g_View.Cheats[0].IsOn, "a after a tap only shows where it is"); Press(HidNpadButton_A); Check(!g_View.Cheats[0].IsOn && !HasPopup(), "a says no at first");
    tap(); { ImGuiWindow* w = ImGui::GetCurrentContext()->OpenPopupStack[0].Window; Tap(w->Pos.x + w->Size.x - 60, w->Pos.y + w->Size.y - 34); }
    Check(g_View.Cheats[0].IsOn, "yes"); tap(); Check(!g_View.Cheats[0].IsOn, "off without a question");
    Tap(right - 100, top + (Row + Note) * 2 + CardGap + ControlHeight / 2); Check(HasPopup(), "names"); Save("f2");
    { ImGuiWindow* w = ImGui::GetCurrentContext()->OpenPopupStack[0].Window; Tap(w->Pos.x + 60, w->Pos.y + 118); }
    printf("chosen %d\n", (int)g_View.Cheats[1].Values[0].Bits); Check(g_View.Cheats[1].Values[0].Bits != 2, "a name");
    // many tabs with long names
    g_View.Cheats.clear(); g_View.Generation++;
    for (const char* group : { "Unlocks", "Features", "Pokemon", "Player", "Money & Items", "Movement", "World" }) for (int i = 0; i < 14; i++) Add("Something", group, -1, i % 2 ? "" : "What it does", i == 5);
    Frames(4); Press(HidNpadButton_Down); Save("h1"); for (int i = 0; i < 4; i++) Press(HidNpadButton_R); Save("h2"); Check(g_Tab == 4, "the fifth tab");
    for (int i = 0; i < 15; i++) Press(HidNpadButton_Down); Save("h3"); { ImGuiWindow* w = FindList("/cheats_"); printf("scroll %g of %g\n", w->Scroll.y, w->ScrollMax.y); Check(w->Scroll.y > 0, "it scrolls"); }
    for (int count = 6; count < 16; count++)
    {
        g_View.Cheats.clear(); g_View.Generation++;
        for (int i = 0; i < count; i++) { CheatView& c = Add("Something", i < count ? "One" : "", -1, i % 3 ? "" : "What it does"); if (i % 4 == 1) c.Values.push_back({ "Number", TalType_S32, 1, 0, 9 }); }
        Frames(2); for (int i = 0; i < count * 2 + 2; i++) Press(HidNpadButton_Down);
        const ImGuiWindow* w = FindList("/cheats_");
        if (w->Scroll.y != w->ScrollMax.y) Check(false, "down reaches the end of each list");
        for (int i = 0; i < count * 2 + 2; i++) Press(HidNpadButton_Up);
        if (w->Scroll.y != 0) Check(false, "and up its start");
    }
    // none
    g_View = {}; g_OtherFiles = 2; g_Online.State = OnlineState::Missing; Frames(4); Save("g1");
    // for another version
    g_OtherFiles = 0;
    g_Online.Others = { { "a.tnx", "Test Game", "1.2.1", "6FC84352F8FF2990", 14, 23 }, { "b.tnx", "Test Game", "", "D00E4F399E411D06", 1, 1 } };
    Frames(4); Save("o1");
    Tap(left + 100, 460); printf("other: %s\n", g_WantedOther.c_str());
    for (int y = 300; y < 560 && g_WantedOther.empty(); y += 8) Tap(left + 100, y);
    Check(g_WantedOther == "a.tnx", "gets the first one"); g_WantedOther.clear();
    g_View = { .Title = "Test Game", .Author = "Talixme" }; g_View.From = "6FC84352F8FF2990"; g_View.Version = "1.2.1"; g_View.Hidden = 9;
    Add("Inf HP", "Player", -1, "Hits still land"); Add("Rupees", "Items", -1, "").ChangesSave = true;
    Frames(4); Save("o2");
    Press(HidNpadButton_Plus); Save("o3"); g_WantsNoOther = false;
    for (int i = 0; i < 9; i++) Press(HidNpadButton_Down);
    Press(HidNpadButton_A); Check(g_WantsNoOther, "removes them"); Press(HidNpadButton_B);
    Press(HidNpadButton_R); Press(HidNpadButton_A); Save("o4"); Check(HasPopup(), "asks before it changes the save");
    printf("sets %d\n", g_Set);
}
