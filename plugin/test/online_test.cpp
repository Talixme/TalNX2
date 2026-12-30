// looks for cheats on the real github, with curl instead of the console's network. needs a folder called sdmc: to work in
#include "../../../tests/check.h"
#include "../engine.h"
#include "../files.h"
#include "../install.h"
#include "../online.h"
#include "../server.h"
#include "http.h"
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/stat.h>
#include <vector>

static std::vector<std::string> g_Loaded;
static std::string g_FakeList; // instead of github's
static bool g_IsOffline, g_IsDamaged;
static std::string g_FakeTag; // of the newest release. files come from the one before
extern const char AppVersion[] = "1.0.0";
static int g_Restarts;
void Server_RestartPlugin() { g_Restarts++; }
bool Http_Get(HttpDownload* download)
{
    g_Loaded.push_back(download->Url);
    if (g_IsOffline)
        return download->Error = "Can't find api.github.com. Is the console online?", false;
    if (!g_FakeTag.empty() && download->Url.find("releases/latest") != std::string::npos)
        return download->Body = "{\"tag_name\": \"" + g_FakeTag + "\"}", true;
    if (!g_FakeList.empty() && download->Url.find("api.github.com") != std::string::npos)
        return download->Body = g_FakeList, true;
    FILE* f = popen(("curl -sfS -m 30 '" + download->Url + "'").c_str(), "r");
    char part[4096];
    for (size_t size; (size = fread(part, 1, sizeof(part), f)) > 0;)
        download->Body.append(part, size);
    const bool ok = pclose(f) == 0;
    if (g_IsDamaged && download->Body.size() > 500000)
        download->Body[400000] ^= 1;
    if (!ok)
        download->Error = "curl failed";
    return ok;
}
void Http_Cancel(HttpDownload* download) { download->IsCancelled = true; }
void Overlay_Log(const char*, ...) {}
u32 Engine_Run(Command&) { return 1; }
GameInfo Engine_GetInfo() { return {}; }
const char* GetErrorText(u32) { return ""; }
bool Overlay_OpenSdCard() { return true; }

static std::string Read(const std::string& path)
{
    std::ostringstream out;
    out << std::ifstream("sdmc:" + path, std::ios::binary).rdbuf();
    return out.str();
}
static void Write(const std::string& path, const std::string& text) { std::ofstream("sdmc:" + path, std::ios::binary) << text; }

static OnlineView Look(const char* build, bool updates = false)
{
    g_Loaded.clear();
    while (!Online_Start(build, updates))
        svcSleepThread(1000000);
    while (Online_Get().State == OnlineState::Busy)
        svcSleepThread(1000000);
    const OnlineView view = Online_Get();
    printf("%s: state %d, %s, error \"%s\", %zu downloads\n", build, (int)view.State, view.File.c_str(), view.Error.c_str(), g_Loaded.size());
    return view;
}

int main()
{
    // the plugin itself. release 1.8.0 and its file are real
    mkdir("sdmc:/kaihen", 0777); mkdir("sdmc:/kaihen/plugins", 0777); mkdir("sdmc:/kaihen/plugins/talnx2", 0777); mkdir("sdmc:/talnx2", 0777);
    const std::string plugin = "/kaihen/plugins/talnx2/talnx2.nso";
    Check(Online_IsNewer("1.8.1", "1.8.0") && Online_IsNewer("1.10.0", "1.9.9") && Online_IsNewer("2.0", "1.9.9") && !Online_IsNewer("1.8.0", "1.8.0") && !Online_IsNewer("1.8", "1.8.0") && !Online_IsNewer("1.7.9", "1.8.0"), "versions");
    Write(plugin, "old");
    const auto install = [](const char* what, UpdateState wanted)
    {
        while (!Online_StartUpdate(true))
            svcSleepThread(1000000);
        while (Online_GetUpdate().State == UpdateState::Busy)
            svcSleepThread(1000000);
        svcSleepThread(50000000);
        const UpdateView view = Online_GetUpdate();
        printf("%s: %d %s \"%s\"\n", what, (int)view.State, view.Version.c_str(), view.Error.c_str());
        Check(view.State == wanted, what);
    };
    for (const char* bad : { "v1.9/../x", "1.9", "v", "vx", "v1.9?a", "v1.9.9999999999999999999" })
        g_FakeTag = bad, install(bad, UpdateState::Failed);
    const auto find = [](UpdateState wanted, const char* what)
    {
        while (!Online_StartUpdate(false)) svcSleepThread(1000000);
        svcSleepThread(100000000);
        while (!Online_StartUpdate(false)) svcSleepThread(1000000);
        svcSleepThread(100000000);
        Check(Online_GetUpdate().State == wanted, what);
    };
    g_FakeTag = "v0.9.9"; install("an older one", UpdateState::Same);
    g_FakeTag = "v99.0.0"; install("a release without files", UpdateState::Failed);
    g_FakeTag = "v1.8.0"; g_IsDamaged = true; install("damaged", UpdateState::Failed); g_IsDamaged = false;
    g_IsOffline = true; install("offline update", UpdateState::Failed); g_IsOffline = false;
    Check(Read(plugin) == "old" && g_Restarts == 0, "nothing changed until now");
    while (!Online_StartUpdate(false)) svcSleepThread(1000000);
    while (Online_GetUpdate().State != UpdateState::Newer) svcSleepThread(1000000);
    Check(Online_GetUpdate().Version == "1.8.0" && Read(plugin) == "old", "only says that there is one");
    g_IsOffline = true; find(UpdateState::Newer, "still knows it when it's offline"); g_IsOffline = false;
    install("installs it", UpdateState::Failed); // Server_RestartPlugin came back
    Check(g_Restarts == 1 && Read(plugin).size() == 870816 && Online_GetHash(Read(plugin)) == "57fedbfbfdadf0ac839ed4cfe99f712ca77ec2f1", "the plugin of the release");
    g_FakeTag.clear();
    while (!Online_StartUpdate(false)) svcSleepThread(1000000);
    svcSleepThread(3000000000);
    printf("the real newest: %d %s\n", (int)Online_GetUpdate().State, Online_GetUpdate().Version.c_str());

    std::string name;
    const std::string folder = "/talnx2/cheats/", mario = "Mario Kart World_D00E4F399E411D06.tnx", mario_build = "D00E4F399E411D06";
    Check(Online_GetHash("") == "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391", "git's hash of an empty file");
    Check(Online_GetHash(std::string(55, 'a')).size() == 40 && Online_GetHash(std::string(49, 'a')) != Online_GetHash(std::string(50, 'a')), "hash");
    Check(Online_CountFiles("[{\"path\":\"../a.tnx\",\"sha\":\"e69de29bb2d1d6434b8b29ae775ad8c2e48c5391\"},{\"path\":\"b.txt\",\"sha\":\"e69de29bb2d1d6434b8b29ae775ad8c2e48c5391\"},{\"path\":\"c.tnx\",\"sha\":\"x\"}]") == 0, "bad names");
    Check(Online_CountFiles("[{\"path\":") == 0 && Online_CountFiles("{\"message\":\"API rate limit exceeded\"}") == 0 && Online_CountFiles("") == 0, "bad lists");

    // names
    Check(Files_GetName("Mario Kart World", "d00e4f399e411d06") == mario, "name");
    Check(Files_GetName(" A: B/C? . ", mario_build) == "A BC_D00E4F399E411D06.tnx" && Files_GetName("???", mario_build) == "Cheats_D00E4F399E411D06.tnx", "what the card can't have");
    Check(Files_GetName(std::string(99, 'a') + "\xC3\xA9", mario_build) == std::string(99, 'a') + "_D00E4F399E411D06.tnx", "a long one");
    Check(Files_GetBuild(mario) == mario_build && Files_GetBuild("a_d00e4f399e411d06.TNX") == mario_build, "build of a name");
    for (const char* bad : { "", ".tnx", "D00E4F399E411D06.tnx", "_D00E4F399E411D06.tnx", "a_D00E4F399E411D0G.tnx", "a_D00E4F399E411D06.tnx.bak", "aD00E4F399E411D06.tnx", "Mario Kart World.tnx" })
        Check(Files_GetBuild(bad).empty(), bad);

    g_FakeTag = "v0.9.9"; install("nothing new", UpdateState::Same);
    g_IsOffline = true; find(UpdateState::Unknown, "says that it can't look"); Check(!Online_GetUpdate().Error.empty(), "and why"); g_IsOffline = false;
    g_FakeTag = "v1.8.0"; find(UpdateState::Newer, "and finds it later"); g_FakeTag.clear();

    // files as they are on github now, or with the new names. it finds both
    OnlineView view = Look(mario_build.c_str());
    Check(view.State == OnlineState::Same, "gets it");
    Check(Files_GetField(Read(folder + mario), "build") == mario_build, "it's on the card with the right name");
    Check(Online_TakeFile(&name) && name == mario && !Online_TakeFile(&name), "says so once");
    int others;
    Check(Files_FindCheats(mario_build, &others).size() == 1 && Files_FindCheats(mario_build, &others)[0].Title == "Mario Kart World", "the menu finds it");
    const std::string right = Read(folder + mario);
    view = Look(mario_build.c_str());
    Check(view.State == OnlineState::Same && g_Loaded.size() == 1 && !Online_TakeFile(&name), "nothing to do, with one request");
    Write(folder + mario, right + "\n# mine\n");
    Check(Look(mario_build.c_str()).State == OnlineState::Changed && Read(folder + mario) == right + "\n# mine\n", "never replaces it by itself");
    Check(Look(mario_build.c_str(), true).State == OnlineState::Same && Read(folder + mario) == right, "replaces it when asked");
    Check(Read(folder + mario + ".bak") == right + "\n# mine\n", "the old one is still there");
    Check(Online_TakeFile(&name) && name == mario, "loads the new one");
    Check(Look("0000000000000000").State == OnlineState::Missing, "no cheats for it");
    Check(Look("0000000000000000").State == OnlineState::Missing && g_Loaded.size() == 1, "knows all files after that");
    for (const char* build : { "E25C90C1C1366388", "6FC84352F8FF2990", "33FA6C2C23848282", "24B7F2793553D9D2", "663C2E087A083F05" })
        Check(Look(build).State == OnlineState::Same && g_Loaded.size() == 2 && Files_FindCheats(build, &others).size() == 1, "the others");
    Check(others == 5, "for other games");

    // cheats of another version
    const auto look = [&](const char* build, u64 title, const char* game, const char* other = "")
    {
        g_Loaded.clear();
        while (!Online_Start(build, false, title, game, other)) svcSleepThread(1000000);
        while (Online_Get().State == OnlineState::Busy) svcSleepThread(1000000);
        const OnlineView view = Online_Get();
        printf("%s: state %d, error \"%s\", %zu downloads\n", build, (int)view.State, view.Error.c_str(), g_Loaded.size());
        for (const OtherCheats& o : view.Others) printf("  %s | %s | %s: %u of %u\n", o.File.c_str(), o.Version.c_str(), o.Build.c_str(), o.Count, o.All);
        return view;
    };
    while (Online_TakeFile(&name)) {}
    view = look("1111111111111111", 0x0100F2C0115B6000, "");
    Check(view.State == OnlineState::Missing && view.Others.size() == 1 && view.Others[0].Build == "6FC84352F8FF2990" && view.Others[0].Count < view.Others[0].All, "the same game with another id");
    Check(look("1111111111111111", 0x0100152000022000, "").Others.size() == 2 && g_Loaded.size() == 1, "two versions, and all are known now");
    Check(look("1111111111111111", 0x0123456789ABC000, "Super Mario Bros.\xE2\x84\xA2 Wonder \xE2\x80\x93 Nintendo Switch 2 Edition").Others.size() == 1, "by its name, from another region");
    Check(look("1111111111111111", 0x0123456789ABC000, "Another Game").Others.empty() && look("1111111111111111", 0x0123456789ABC000, "").Others.empty(), "another game");
    Check(!Online_TakeFile(&name), "nothing by itself");
    const std::string zelda = "The Legend of Zelda - Tears of the Kingdom_6FC84352F8FF2990.tnx";
    view = look("1111111111111111", 0x0100F2C0115B6000, "", zelda.c_str());
    Check(view.State == OnlineState::Missing && Online_TakeFile(&name) && name == "The Legend of Zelda - Tears of the Kingdom_1111111111111111.tnx", "gets it");
    const std::string changed = Read(folder + name);
    Check(Files_GetField(changed, "build") == "1111111111111111" && Files_GetField(changed, "from") == "6FC84352F8FF2990" && Files_GetField(changed, "game") == "0400F2C0115B6001", "says where it's from");
    Check(changed.size() == Read(folder + zelda).size() + 22, "and nothing else is different");
    Check(look("1111111111111111", 0x0100F2C0115B6000, "").Others.empty(), "no offer when there is a file");
    Check(look("1111111111111112", 0, "", "nothing.tnx").State == OnlineState::Failed, "a file that isn't there");
    Files_Delete(folder + name);

    // a list with 5000 names takes one request, and only one file is loaded
    const std::string hash = Online_GetHash(right);
    g_FakeList = "{\"tree\": [";
    for (int i = 0; i < 5000; i++)
    {
        char text[200];
        snprintf(text, sizeof(text), "{\"path\": \"Game %d_%016X.tnx\", \"mode\": \"100644\", \"type\": \"blob\", \"sha\": \"%s\", \"size\": 1},", i, i + 1, hash.c_str());
        g_FakeList += text;
    }
    g_FakeList += "]}";
    u64 start = armGetSystemTick();
    Check(Look("0000000000001389").State == OnlineState::Missing && g_Loaded.size() == 1, "5000 names");
    Check(Look("0000000000001000").State == OnlineState::Failed, "a name with the wrong build");
    printf("%lu ms\n", (unsigned long)((armGetSystemTick() - start) / 1000000));

    g_FakeList = "[{\"path\":\"" + mario + "\",\"sha\":\"e69de29bb2d1d6434b8b29ae775ad8c2e48c5391\"}]";
    Check(Look(mario_build.c_str(), true).State == OnlineState::Failed && Read(folder + mario) == right, "a file that isn't what github said");
    g_FakeList = "<html>";
    Check(Look(mario_build.c_str()).State == OnlineState::Failed, "a bad answer");
    g_IsOffline = true;
    Check(Look(mario_build.c_str()).State == OnlineState::Failed, "offline");
    Online_Start(mario_build, false);
    Online_Reset();
    svcSleepThread(200000000);
    Check(Online_Get().State == OnlineState::None && !Online_TakeFile(&name), "forgets it for the next game");

    Check(Online_IsAutomatic(), "automatic at first");
    Online_SetAutomatic(false);
    Check(!Online_IsAutomatic(), "off");
    Online_SetAutomatic(true);
    Check(Online_IsAutomatic(), "on");

    // what people and older programs put there
    const auto age = [](const std::string& path, int seconds) { timespec times[2] = { { time(nullptr) - seconds, 0 }, { time(nullptr) - seconds, 0 } }; utimensat(AT_FDCWD, ("sdmc:" + path).c_str(), times, 0); };
    const auto count = [&] { return Files_FindCheats(mario_build, &others).size(); };
    mkdir("sdmc:/talnx2/trainers", 0777);
    age(folder + mario, 100);
    Write("/talnx2/trainers/" + mario_build + ".tnx", right + "new");
    Write("/talnx2/trainers/other.tnx", "other");
    Check(count() == 1 && Read(folder + mario) == right + "new" && Read(folder + "other.tnx") == "other", "moves and renames them");
    Check(Read(folder + mario + ".bak") == right, "the one before stays");
    Check(opendir("sdmc:/talnx2/trainers") == nullptr, "the old folder is gone");
    Write(folder + "my cheats.tnx", right + "older");
    age(folder + "my cheats.tnx", 1000);
    Check(count() == 1 && Read(folder + mario) == right + "new" && Read(folder + "my cheats.tnx.bak") == right + "older", "an older one doesn't win");
    age(folder + mario, 100);
    Write(folder + "Another Title_" + mario_build + ".tnx", right + "x");
    Check(count() == 1 && Files_FindCheats(mario_build, &others)[0].Title == "Another Title", "the newest of two right names");
    Check(Files_SaveCheats(right, &name).empty() && name == mario && count() == 1 && Read(folder + mario) == right, "saving puts the other one away");
    Check(!Files_SaveCheats("title=x\nbuild=1234\n", &name).empty(), "without a build id");
    for (int i = 0; i < 3000; i++)
    {
        char text[60];
        snprintf(text, sizeof(text), "Game %d_%016X.tnx", i, i + 1);
        Write(folder + text, "tnx=1");
    }
    start = armGetSystemTick();
    Check(count() == 1 && others >= 3000, "3000 files");
    printf("%lu ms\n", (unsigned long)((armGetSystemTick() - start) / 1000000));
    puts("ok");
}
