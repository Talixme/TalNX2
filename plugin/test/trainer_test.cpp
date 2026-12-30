// what is remembered between starts of a game, names for values, and which game runs with layeredfs. needs a folder called sdmc:
#include "../../../tests/check.h"
#include "../engine.h"
#include "../install.h"
#include "../trainer.h"
#include <fcntl.h>
#include <fstream>
#include <math.h>
#include <string.h>
#include <sys/stat.h>

const u8 HelperData[0x100] = { 'N', 'S', 'O', '0' }, Helper32Data[0x120] = "NSO0................................................................", FlowHelperData[0x100] = {};
const size_t Helper32Size = sizeof(Helper32Data), HelperSize = 0x100, FlowHelperSize = 0x100;
void Overlay_Log(const char*, ...) {}
bool Overlay_OpenSdCard() { return true; }
bool Overlay_ReplaceFile(const char* path, const char*, const void* data, size_t size) { FILE* f = fopen(path, "wb"); if (f == nullptr) return false; fwrite(data, 1, size, f); return fclose(f) == 0; }
GameInfo Engine_GetInfo() { GameInfo info = {}; info.Pid = 1; info.Main = 0x1000; return info; }
static std::vector<std::vector<u32>> g_Caves; // the words of each time that one was turned on
static u32 g_LastSet;
static bool g_IsPaused;
static int g_AnswersLeft = -1; // the game is paused after that many commands
u32 Engine_Run(Command& command)
{
    if (g_AnswersLeft > 0 && --g_AnswersLeft == 0) { g_AnswersLeft = -1; g_IsPaused = true; }
    if (g_IsPaused) return TalError_Timeout;
    if (command.Op == TalOp_CaveOn) { const u32* words = (const u32*)command.Input; g_Caves.push_back({ words, words + command.Args[3] }); }
    if (command.Op == TalOp_CaveSet) g_LastSet = command.Args[2];
    if (command.Op == TalOp_Read && command.OutputSize == 4) { const u32 code = 0x11223344; memcpy(command.Output, &code, 4); }
    command.Rets[0] = 1;
    return 0;
}
u32 Engine_ReadDirect(u64, void*, u32, u64*) { return 1; }
u32 Engine_WalkDirect(std::vector<MemoryInfo>*, u64) { return 1; }
std::string Engine_Inject(u64, u64) { return ""; }
const char* GetErrorText(u32) { return "error"; }

static const std::string Build = "EC47E6F8846D2A7B";
static std::string File(const std::string& more = "", const std::string& build = Build)
{
    return "tnx=1\ntitle=Game\nbuild=" + build + "\n"
        "[cheat]\nname=Inf HP\nvalue=HP;s32;100;1;999\nfreeze=10;;s32;@0\n"
        "[cheat]\nname=Coins\nnote=CHANGES YOUR SAVE FOREVER. Sets Them Once\nvalue=Coins;s32;5;0;999\nonce=20;;s32;@0\n"
        "[cheat]\nname=Weapons\nfreeze=30;;s32;1\n"
        "[cheat]\nname=Ammo\nparent=2\nfreeze=40;;s32;1\n"
        "[cheat]\nname=Power-Up\nnote=Any One Gives You This. 1 Super, 2 Fire, 3 Elephant\nvalue=Power-Up;s32;3;1;9\nnames=1:Super;2:Fire;3:Elephant\nfreeze=50;;s32;@0\n" + more;
}
static void Work() { while (Trainer_Update()) {} }
static std::string On()
{
    std::string text;
    for (const CheatView& cheat : Trainer_Get().Cheats)
        text += cheat.IsOn && cheat.IsApplied ? '1' : cheat.IsOn || cheat.IsApplied ? '?' : '0';
    return text;
}
static s32 Value(int cheat) { return Trainer_Get().Cheats[cheat].Values[0].Bits; }
static void Write(const std::string& path, const std::string& text, int age)
{
    for (size_t at = path.find('/'); at != std::string::npos; at = path.find('/', at + 1))
        mkdir(path.substr(0, at).c_str(), 0777);
    std::ofstream(path, std::ios::binary) << text;
    timespec times[2] = { { time(nullptr) - age, 0 }, { time(nullptr) - age, 0 } };
    utimensat(AT_FDCWD, path.c_str(), times, 0);
}

int main()
{
    // for another version of the game: only what finds its place with a pattern, and never at the old one
    {
        const std::string site = "10|44 33 22 11|0;", cave = "11223344;1F2003D51F2003D51F2003D500000014;";
        const std::string cheats = "[cheat]\nname=Pattern\ncave=" + site + cave + "0:1:0,3:2:0;\n[cheat]\nname=Target\ncave=" + site + cave + "0:0:1234,3:2:0;\n[cheat]\nname=Inside\nparent=1\npatch=" + site +
            "44332211;00000000\n[cheat]\nname=Place\npatch=10;44332211;00000000\n[cheat]\nname=Pointer\nfreeze=60;;s32;1\n[cheat]\nname=Group\n[cheat]\nname=Patch\nparent=5\npatch=" + site + "44332211;00000000\n";
        u32 all;
        Check(Trainer_CountPortable("tnx=1\nbuild=1\n" + cheats, &all) == 3 && all == 7, "what can work in another version");
        Check(Trainer_CountPortable("nothing", &all) == 0 && all == 0, "a wrong file");
        Check(Trainer_Load("tnx=1\nbuild=1111111111111111\nfrom=0123456789ABCDEF\n" + cheats).empty(), "from another version");
        const TrainerView view = Trainer_Get();
        Check(view.Cheats.size() == 3 && view.Hidden == 4 && view.From == "0123456789ABCDEF" && view.Cheats[1].Name == "Group" && view.Cheats[2].Parent == 1, "the others aren't there");
        Trainer_SetOn(0, true);
        Work();
        Check(!Trainer_Get().Cheats[0].IsApplied && Trainer_Get().Cheats[0].Error == "Pattern not found in this version", "the old place doesn't count, although it looks right");
        Trainer_SetOn(0, false);
        Check(Trainer_Load("tnx=1\nbuild=1111111111111111\n" + cheats).empty() && Trainer_Get().Cheats.size() == 7, "in its own version all are there");
        Trainer_SetOn(0, true); Work(); Check(Trainer_Get().Cheats[0].IsApplied, "and the old place counts");
        Trainer_SetOn(0, false); Work();
        Trainer_Unload(); Work(); Trainer_SetLast("0000000000000000", ""); g_Caves.clear();
        std::string build, text;
        Trainer_TakeLast(&build, &text);
    }

    std::string build, text;
    Check(Trainer_Load(File()).empty(), "loads");
    TrainerView view = Trainer_Get();
    Check(view.Cheats[1].ChangesSave && view.Cheats[1].Note == "Sets Them Once" && !view.Cheats[0].ChangesSave, "changes the save");
    Check(view.Cheats[4].Values[0].Names.size() == 3 && view.Cheats[4].Values[0].Names[1].Name == "Fire" && view.Cheats[4].Values[0].Names[1].Bits == 2, "names");
    Check(view.Cheats[4].Note == "Any One Gives You This.", view.Cheats[4].Note.c_str());
    for (const char* bad : { "names=1", "names=x:y", "names=1:", "names=" })
        Check(!Trainer_Load(File("[cheat]\nname=x\nvalue=V;s32;1;0;0\n" + std::string(bad) + "\n")).empty(), bad);
    Check(!Trainer_Load(File("[cheat]\nname=x\nnames=1:a\n")).empty(), "names without a value");
    Check(Trainer_Load(File("[cheat]\nname=x\nfuture=1\n")).empty(), "what a newer version adds");
    Check(Trainer_Load(File()).empty() && On() == "00000" && Trainer_Get().LastCount == 0 && !Trainer_TakeLast(&build, &text), "everything starts off");

    for (const int i : { 0, 1, 2, 3 })
        Trainer_SetOn(i, true);
    Trainer_SetValue(0, 0, 500);
    Trainer_SetValue(4, 0, 2);
    Work();
    Check(On() == "11110" && Trainer_TakeLast(&build, &text) && build == Build && !Trainer_TakeLast(&build, &text), "says once that something is new");
    printf("%s", text.c_str());
    // sent again from the pc, with one more cheat and other limits
    Check(Trainer_Load(File("[cheat]\nname=New\nfreeze=60;;s32;1\n")).empty(), "again");
    Work();
    Check(On() == "101100" && Value(0) == 500 && Value(4) == 2 && Trainer_Get().LastCount == 0, "what was on comes back on, but not what changes the save");
    std::string smaller = File();
    smaller.replace(smaller.find("100;1;999"), 9, "100;1;200");
    Check(Trainer_Load(smaller).empty() && Value(0) == 100, "a value outside of the new limits");
    Trainer_Unload();
    Check(Trainer_Load(File()).empty() && Trainer_Get().Cheats[0].IsOn, "the reload button");

    // the game starts again
    Trainer_TakeLast(&build, &text);
    const auto start = [&](bool is_new_plugin)
    {
        Trainer_Forget();
        Trainer_Unload();
        if (is_new_plugin)
            Trainer_SetLast("0000000000000000", "");
        Trainer_SetLast(Build, text);
        Check(Trainer_Load(File()).empty(), "loads after a start");
        Work();
    };
    for (const bool is_new_plugin : { false, true })
    {
        start(is_new_plugin);
        Check(On() == "00000" && Value(0) == 500 && Value(4) == 2 && Trainer_Get().LastCount == 3, "off, with the values and the button");
    }
    Trainer_SetOn(4, true); Trainer_SetOn(4, false); Trainer_SetOn(2, true);
    Check(Trainer_Get().LastCount == 2 && Trainer_TakeLast(&build, &text), "one was turned on by hand");
    start(true);
    Check(Trainer_Get().LastCount == 3, "the others aren't forgotten");
    Trainer_TurnOnLast(); Work();
    Check(On() == "10110" && Trainer_Get().LastCount == 0, "turns them on, but not what changes the save");
    for (const int i : { 0, 2, 3 })
        Trainer_SetOn(i, false);
    Work(); Trainer_TakeLast(&build, &text); start(true);
    Check(Trainer_Get().LastCount == 0, "nothing was on");
    Trainer_SetOn(0, true); Work();
    Check(Trainer_Load(File("", "1111111111111111")).empty() && !Trainer_Get().Cheats[0].IsOn && Value(0) == 100, "nothing goes to another game");
    Trainer_SetLast("2222222222222222", "on\nvalue\t=\nvalue\tx\n\n=\non\tInf HP\t\nvalue\tInf HP\t\tHP=zz\n");
    Check(Trainer_Load(File("", "2222222222222222")).empty() && Trainer_Get().LastCount == 1, "a damaged file");

    // the game can run a cave before its values are set
    const std::string cave = "[cheat]\nname=Speed\nvalue=Speed;f32;1.5;0;9\ncave=100;11223344;1F2003D51F2003D5;;1:0\n";
    Check(Trainer_Load("tnx=1\ntitle=Game\nbuild=3333333333333333\n" + cave).empty(), "loads a cave");
    Trainer_SetOn(0, true); Work();
    Check(On() == "1" && g_Caves.size() == 1 && g_Caves[0][0] == 0xD503201F && g_Caves[0][1] == 0x3FC00000, "a cave has its values from the start");
    Trainer_SetOn(0, false); Work();
    const float two = 2; u32 bits; memcpy(&bits, &two, 4);
    Trainer_SetValue(0, 0, bits); Trainer_SetOn(0, true); Work();
    Check(On() == "1" && g_Caves.size() == 2 && g_Caves[1] == g_Caves[0] && g_LastSet == bits, "the same words again, so that the helper uses the same place, and then the new value");

    // a paused game doesn't answer. the cheat stays on, and works when the game goes on
    const auto update = [](int times) { while (times-- > 0) Trainer_Update(); };
    Trainer_SetOn(0, false); Work();
    g_IsPaused = true;
    Trainer_SetOn(0, true); update(50);
    Check(Trainer_Get().Cheats[0].IsOn && !Trainer_Get().Cheats[0].IsApplied && Trainer_Get().Cheats[0].Error.find("Waiting") == 0, "waits for a paused game");
    g_IsPaused = false; update(50);
    Check(On() == "1" && Trainer_Get().Cheats[0].Error.empty(), "and goes on with it");
    g_IsPaused = true;
    Trainer_SetValue(0, 0, 0x40400000); update(50);
    g_IsPaused = false; update(50);
    Check(On() == "1" && g_LastSet == 0x40400000 && Trainer_Get().Cheats[0].Error.empty(), "a value of a paused game");
    g_IsPaused = true;
    Trainer_SetOn(0, false); update(50);
    g_IsPaused = false; update(50);
    Check(On() == "0" && Trainer_Get().Cheats[0].Error.empty(), "off in a paused game");
    g_IsPaused = true;
    Trainer_SetOn(0, true); update(50); Trainer_SetOn(0, false);
    g_IsPaused = false; update(50);
    Check(On() == "0" && Trainer_Get().Cheats[0].Error.empty(), "on and off again while it's paused");
    for (int answers = 1; answers < 6; answers++)
    {
        g_AnswersLeft = answers;
        Trainer_SetOn(0, true); update(50);
        g_AnswersLeft = -1; g_IsPaused = false; update(50);
        Check(On() == "1" && Trainer_Get().Cheats[0].Error.empty(), "paused in the middle of it");
        Trainer_SetOn(0, false); update(50);
        Check(On() == "0", "off after that");
    }
    // other errors are still errors
    Check(Trainer_Load("tnx=1\ntitle=Game\nbuild=3333333333333333\n[cheat]\nname=Other\ncave=100;55667788;1F2003D5;;\n").empty(), "loads another cave");
    Trainer_SetOn(0, true); update(50);
    Check(On() == "0" && !Trainer_Get().Cheats[0].Error.empty(), "code that is different");

    // the logs are like those of nx2-flow 0.9.2
    GameInfo game = {};
    std::string name;
    game.Pid = 5; game.ProgramId = 0x0400486024dec000; game.BuildId = "D00E4F399E411D06";
    const auto log = [](const char* title, const char* id) { return std::string(title) + " (" + id + "), a native game, by kaiHEN's LayeredFS (nx2-flow 0.9.2)\nthe donor: 0400486024dec000, The Legend of Zelda: Ocarina of Time (runs as 0400486024dec000)\nthe game's code and files are in sdmc:/kaihen/contents/0400486024dec000\n"; };
    Write("sdmc:/nx2-flow/0400a3a01ee4c000/layered-log.txt", log("Pok\u00e9mon Pokopia", "0400a3a01ee4c000"), 500);
    Write("sdmc:/nx2-flow/0400c3f00006e000/layered-log.txt", log("Mario Kart World", "0400c3f00006e000"), 100);
    Write("sdmc:/nx2-flow/0400000000001000/layered-log.txt", "Other (0400000000001000), a native game\nin sdmc:/kaihen/contents/0400000000002000\n", 10);
    Check(Install_FindTitle(game, &name) == game.ProgramId && name.empty(), "a game in its own place");
    std::string nso(0x100, 0);
    memcpy(nso.data(), "NSO0", 4); memcpy(&nso[0x40], "\xD0\x0E\x4F\x39\x9E\x41\x1D\x06", 8);
    Write("sdmc:/kaihen/contents/0400486024dec000/exefs/main", nso, 100);
    game.Pid = 6;
    Check(Install_FindTitle(game, &name) == 0x0400c3f00006e000 && name == "Mario Kart World", "mario kart world in the place of ocarina of time");
    game.Pid = 7; game.BuildId = "33FA6C2C23848282";
    Check(Install_FindTitle(game, &name) == game.ProgramId && name.empty(), "ocarina of time itself");
    game.Pid = 8; game.BuildId = "D00E4F399E411D06"; game.IsFromFlow = true;
    Check(Install_FindTitle(game, &name) == game.ProgramId, "the game loader knows it already");

    // each game gets the helper that fits its code, also if it has the other one
    const auto npdm = [](char flags) { std::string t(0x80, 0); memcpy(t.data(), "META", 4); t[12] = flags; return t; };
    const std::string games = "sdmc:/nx2-flow/games/", ours((const char*)HelperData, sizeof(HelperData)), ours32((const char*)Helper32Data, sizeof(Helper32Data));
    for (const auto& [game, flags] : { std::pair("Old", 4), std::pair("New", 5) })
    {
        Write(games + game + "/exefs/main", "x", 0);
        Write(games + game + "/exefs/main.npdm", npdm(flags), 0);
    }
    const auto read = [&](const std::string& path) { std::string text(0x20000, 0); FILE* f = fopen(path.c_str(), "rb"); text.resize(f ? fread(text.data(), 1, text.size(), f) : 0); if (f) fclose(f); return text; };
    const auto has = [&](const char* game) { const std::string text = read(games + game + "/exefs/subsdk7"); return text.empty() ? 0 : text == ours32 ? 32 : text == ours ? 64 : 1; };
    Check(Install_Prepare() >= 1 && has("New") == 64 && has("Old") == 32, "both kinds of games get their helper");
    Check(Install_Prepare() == 0, "once");
    Write(games + "Old/exefs/subsdk7", ours, 0);
    Write(games + "New/exefs/subsdk7", ours32, 0);
    Check(Install_Prepare() == 2 && has("New") == 64 && has("Old") == 32, "the wrong one is replaced");
    // an installed game, that has no folder
    const std::string installed = "sdmc:/kaihen/contents/0100152000022000/exefs/subsdk7";
    Check(Install_Add(0x0100152000022000, true).empty() && read(installed) == ours32 && Install_IsAdded(0x0100152000022000), "an installed 32-bit game");
    Check(Install_Prepare() == 0 && read(installed) == ours32, "which stays");
    std::string older = ours32;
    older[0x50] ^= 1;
    Write(installed, older, 0);
    Check(Install_Prepare() == 1 && read(installed) == ours32, "and gets newer ones of its kind");
    puts("ok");
}
