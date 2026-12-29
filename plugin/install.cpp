#include "install.h"
#include "engine.h"
#include "nx2-imgui/overlay.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// of an nso file. the id is the same for all versions of the module, but the header also has hashes of the rest
static constexpr size_t HeaderSize = 0x100, IdOffset = 0x40, IdSize = 16;
static constexpr char Contents[] = "sdmc:/kaihen/contents";

enum Slot { Slot_Empty, Slot_Other, Slot_Ours, Slot_OldOurs, Slot_Ours32, Slot_OldOurs32 };
static bool IsOurs(Slot slot) { return slot >= Slot_Ours; }

static Slot ReadSlot(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (f == nullptr)
        return errno == ENOENT ? Slot_Empty : Slot_Other;
    u8 header[HeaderSize];
    const bool is_nso = fread(header, 1, sizeof(header), f) == sizeof(header) && memcmp(header, "NSO0", 4) == 0;
    fclose(f);
    if (is_nso && memcmp(header + IdOffset, HelperData + IdOffset, IdSize) == 0)
        return memcmp(header, HelperData, sizeof(header)) == 0 ? Slot_Ours : Slot_OldOurs;
    if (is_nso && memcmp(header + IdOffset, Helper32Data + IdOffset, IdSize) == 0)
        return memcmp(header, Helper32Data, sizeof(header)) == 0 ? Slot_Ours32 : Slot_OldOurs32;
    return Slot_Other;
}

static std::string GetFolder(u64 program_id)
{
    char text[64];
    snprintf(text, sizeof(text), "%s/%016lx", Contents, (unsigned long)(program_id & ~0xFFFul));
    return text;
}

static std::string GetSlot(const std::string& folder, int slot) { return folder + "/exefs/subsdk" + std::to_string(slot); }

bool Install_IsAdded(u64 program_id)
{
    if (!Overlay_OpenSdCard())
        return false;
    for (int slot = 0; slot < 10; slot++)
        if (const Slot found = ReadSlot(GetSlot(GetFolder(program_id), slot)); found == Slot_Ours || found == Slot_Ours32)
            return true;
    return false;
}

static int RemoveFrom(const std::string& folder)
{
    int count = 0;
    for (int slot = 0; slot < 10; slot++)
    {
        const std::string path = GetSlot(folder, slot);
        const Slot found = ReadSlot(path);
        if (!IsOurs(found))
            continue;
        if (remove(path.c_str()) != 0)
            return -1;
        count++;
    }
    if (count != 0)
        fsdevCommitDevice("sdmc");
    return count;
}

// a game doesn't start with a module of the other kind
static bool Is32Bit(const std::string& folder)
{
    FILE* f = fopen((folder + "/exefs/main.npdm").c_str(), "rb");
    if (f == nullptr)
        return false;
    u8 header[16];
    const bool is_right = fread(header, 1, sizeof(header), f) == sizeof(header) && memcmp(header, "META", 4) == 0;
    fclose(f);
    return is_right && (header[12] & 1) == 0;
}

static std::string AddTo(const std::string& folder, bool is_32_bit)
{
    if (RemoveFrom(folder) < 0)
        return "Can't remove the old helper";
    // if one of these fails, opening the file does too
    mkdir(Contents, 0777);
    mkdir(folder.c_str(), 0777);
    mkdir((folder + "/exefs").c_str(), 0777);
    // from the back, where mods don't replace files of the game
    for (const int slot : { 7, 6, 8, 9, 5, 4, 3 })
    {
        const std::string path = GetSlot(folder, slot);
        if (ReadSlot(path) != Slot_Empty)
            continue;
        const std::string temporary = folder + "/talnx2.tmp";
        remove(temporary.c_str());
        if (!Overlay_ReplaceFile(path.c_str(), temporary.c_str(), is_32_bit ? Helper32Data : HelperData, is_32_bit ? Helper32Size : HelperSize) || ReadSlot(path) != (is_32_bit ? Slot_Ours32 : Slot_Ours))
        {
            // a game doesn't start with a broken file
            remove(path.c_str());
            fsdevCommitDevice("sdmc");
            return "Can't write " + path;
        }
        return "";
    }
    return "There is no free subsdk in " + folder;
}

std::string Install_Add(u64 program_id, bool is_32_bit)
{
    if (program_id == 0)
        return "The game's ID isn't known";
    return Overlay_OpenSdCard() ? AddTo(GetFolder(program_id), is_32_bit || Is32Bit(GetFolder(program_id))) : "Can't open the SD card";
}

// ---- nx2-flow's game loader

const char StartingText[] = "The game is still starting. Try it again when it shows something";
static constexpr char FlowFolder[] = "sdmc:/nx2-flow";

static std::string ReadText(const std::string& path, size_t most)
{
    std::string text;
    // nx2-flow writes the log now and then, and it can't be opened meanwhile
    FILE* f = nullptr;
    for (int i = 0; i < 5 && (f = fopen(path.c_str(), "rb")) == nullptr && errno != ENOENT; i++)
        svcSleepThread(50000000);
    if (f == nullptr)
        return "";
    text.resize(most);
    text.resize(fread(text.data(), 1, most, f));
    fclose(f);
    return text;
}

// what is between start and end, in the last line that has them
static std::string FindBetween(const std::string& text, const std::string& start, char end)
{
    const size_t at = text.rfind(start);
    if (at == std::string::npos)
        return "";
    const size_t first = at + start.size(), last = text.find(end, first);
    return last == std::string::npos ? "" : text.substr(first, last - first);
}

static std::string GetSetting(const std::string& text, const std::string& name)
{
    size_t start = 0;
    while (start < text.size())
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(start, end - start);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (line.compare(0, name.size() + 1, name + '=') == 0)
            return line.substr(name.size() + 1);
        start = end + 1;
    }
    return "";
}

struct FlowGame { std::string Home, Log; u64 Main = 0, Title = 0, StartedAt = 0; };

// an old log stays after a game ends, and nx2-flow's own menu can have its code at the same address. the code of a game is a module of its
// own there, with its file one page before the code
static bool IsModuleAt(u64 image)
{
    std::vector<MemoryInfo> regions;
    if (Engine_WalkDirect(&regions, 4096) != 0)
        return false;
    for (const MemoryInfo& region : regions)
        if (region.addr == image)
            return (region.perm & Perm_X) != 0;
    char magic[4];
    u64 missing;
    return Engine_ReadDirect(image + 0x10, magic, sizeof(magic), &missing) == 0 && missing == 0 && memcmp(magic, "NRO0", 4) == 0;
}

static std::string FindFlowGame(FlowGame* out)
{
    if (!Overlay_OpenSdCard())
        return "Can't open the SD card";
    // each game has a folder with a log of its last start. the one that runs now has its code where the log says
    DIR* folder = opendir(FlowFolder);
    while (const dirent* entry = folder != nullptr ? readdir(folder) : nullptr)
    {
        const std::string name = entry->d_name;
        if (name.size() != 16 || name.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            continue;
        const std::string path = std::string(FlowFolder) + '/' + name, text = ReadText(path + "/log.txt", 0x40000);
        const u64 main = strtoull(FindBetween(text, "] main: whole, at 0x", ' ').c_str(), nullptr, 16);
        u32 word;
        u64 missing;
        if (main == 0 || Engine_ReadDirect(main, &word, sizeof(word), &missing) != 0 || missing != 0)
            continue;
        const std::string place = FindBetween(text, "] main: whole, at 0x", ':');
        if (const u64 image = strtoull(FindBetween(place, "(its image at 0x", ')').c_str(), nullptr, 16); image != 0 && !IsModuleAt(image))
            continue;
        // games often are at the same address, and an old log stays
        const u64 started_at = strtoull(ReadText(path + "/running", 32).c_str(), nullptr, 10);
        if (out->Home.empty() || started_at >= out->StartedAt)
            *out = { path, text, main, strtoull(name.c_str(), nullptr, 16), started_at };
    }
    if (folder != nullptr)
        closedir(folder);
    return out->Home.empty() ? "Can't find this game in /nx2-flow. Is it a Switch 2 game?" : "";
}

static std::string FindLayeredGame(u64 program_id, const std::string& build, u64* title)
{
    if (!Overlay_OpenSdCard())
        return "";
    char id[20];
    snprintf(id, sizeof(id), "%016lx", (unsigned long)program_id);
    // the game's code is in the folder of the other title, so it has the same build id. a newer nx2-flow puts it back when it opens
    u8 header[HeaderSize] = {};
    FILE* f = fopen((std::string(Contents) + '/' + id + "/exefs/main").c_str(), "rb");
    if (f == nullptr)
        return "";
    const bool ok = fread(header, 1, sizeof(header), f) == sizeof(header) && memcmp(header, "NSO0", 4) == 0;
    fclose(f);
    std::string found;
    for (int i = 0; ok && i < 8; i++)
    {
        char digits[4];
        snprintf(digits, sizeof(digits), "%02X", header[IdOffset + i]);
        found += digits;
    }
    if (strcasecmp(found.c_str(), build.c_str()) != 0)
        return "";
    // several games can have been there. the last one still is
    std::string name;
    time_t newest = 0;
    DIR* folder = opendir(FlowFolder);
    while (const dirent* entry = folder != nullptr ? readdir(folder) : nullptr)
    {
        const std::string path = std::string(FlowFolder) + '/' + entry->d_name + "/layered-log.txt";
        struct stat info;
        if (strlen(entry->d_name) != 16 || stat(path.c_str(), &info) != 0 || info.st_mtime < newest)
            continue;
        // like: Mario Kart World (0400c3f00006e000), a native game
        const std::string text = ReadText(path, 0x4000), end = std::string(" (") + entry->d_name + ")";
        const size_t at = text.find(end);
        if (text.find(std::string("/kaihen/contents/") + id) == std::string::npos || at == std::string::npos || at >= text.find('\n'))
            continue;
        newest = info.st_mtime;
        name = text.substr(0, at);
        *title = strtoull(entry->d_name, nullptr, 16);
    }
    if (folder != nullptr)
        closedir(folder);
    return name;
}

u64 Install_FindTitle(const GameInfo& game, std::string* name)
{
    static Mutex lock;
    static u64 pid, title;
    static std::string build, found;
    if (game.Pid == 0 || game.IsFromFlow || game.BuildId.empty())
        return game.ProgramId;
    mutexLock(&lock);
    if (pid != game.Pid || build != game.BuildId)
    {
        pid = game.Pid;
        build = game.BuildId;
        title = game.ProgramId;
        found = FindLayeredGame(game.ProgramId, build, &title);
    }
    const u64 result = title;
    *name = found;
    mutexUnlock(&lock);
    return result;
}

std::string Install_StartInFlow(u64* title)
{
    FlowGame game;
    const std::string error = FindFlowGame(&game);
    *title = game.Title;
    if (!error.empty())
        return error;
    // earlier, the game doesn't have its memory yet, and must not find it in use
    // the second one comes after some seconds, for games that don't use nvn
    const bool has_started = game.Log.find("[nvn]") != std::string::npos || game.Log.find("[watch] look ") != std::string::npos;
    return has_started ? Engine_Inject(game.Main, game.Title) : StartingText;
}

std::string Install_AddToFlow(u64* title)
{
    FlowGame game;
    const std::string error = FindFlowGame(&game);
    *title = game.Title;
    if (!error.empty())
        return error;
    const std::string &home = game.Home, &log = game.Log;
    const std::string settings = ReadText(home + "/game.cfg", 0x4000);
    if (GetSetting(settings, "mods") == "off" || GetSetting(settings, "hooks") == "off")
        return "Turn on Mods and Code mods in nx2-flow's options of the game first";
    std::string set = GetSetting(settings, "modson");
    set = set.substr(0, set.find('|'));
    if (set.empty())
        set = GetSetting(settings, "modset");
    std::string path = home;
    for (const std::string& part : set.empty() ? std::vector<std::string>{ "mods", "Code" } : std::vector<std::string>{ "modsets", set, "Code" })
        mkdir((path += '/' + part).c_str(), 0777);

    // it only takes files that were made for this game and version
    const std::string version = FindBetween(log, "display version from NUP: \"", '"');
    std::vector<u8> data(FlowHelperData, FlowHelperData + FlowHelperSize);
    if (version.size() > 31)
        return "The game's version is too long";
    memcpy(&data[8], title, sizeof(*title));
    memcpy(&data[16], version.c_str(), version.size() + 1);
    path += "/talnx2.nxh";
    return Overlay_ReplaceFile(path.c_str(), (home + "/talnx2.tmp").c_str(), data.data(), data.size()) ? "" : "Can't write " + path;
}

// ---- before a game starts

static constexpr char ManualFlag[] = "sdmc:/talnx2/manual.flag";

static bool Exists(const std::string& path)
{
    struct stat info;
    return stat(path.c_str(), &info) == 0;
}

// each game has a folder in one of these. nx2-flow moves its exefs from the first one into the second one to start it
static std::vector<std::string> FindFolders()
{
    std::vector<std::string> found;
    std::string games = GetSetting(ReadText(std::string(FlowFolder) + "/menu.cfg", 0x4000), "games");
    if (games.empty() || games[0] != '/')
        games = "/nx2-flow/games";
    for (const std::string& root : { "sdmc:" + games, std::string(Contents) })
    {
        DIR* folder = opendir(root.c_str());
        while (const dirent* entry = folder != nullptr ? readdir(folder) : nullptr)
            if (entry->d_name[0] != '.' && found.size() < 500 && Exists(root + '/' + entry->d_name + "/exefs"))
                found.push_back(root + '/' + entry->d_name);
        if (folder != nullptr)
            closedir(folder);
    }
    return found;
}

bool Install_IsAutomatic() { return Overlay_OpenSdCard() && !Exists(ManualFlag); }

void Install_SetAutomatic(bool is_on)
{
    if (!Overlay_OpenSdCard())
        return;
    mkdir("sdmc:/talnx2", 0777);
    if (is_on)
        remove(ManualFlag);
    else if (FILE* f = fopen(ManualFlag, "wb"); f != nullptr)
        fclose(f);
    fsdevCommitDevice("sdmc");
}

int Install_Prepare()
{
    if (!Overlay_OpenSdCard())
        return 0;
    const bool adds = Install_IsAutomatic();
    int count = 0;
    for (const std::string& folder : FindFolders())
    {
        // folders without the game's code are of installed games. the user said there which kind it is
        const bool has_code = Exists(folder + "/exefs/main");
        bool is_32_bit = Is32Bit(folder), has_any = false, is_right = true;
        for (int slot = 0; slot < 10; slot++)
        {
            const Slot found = ReadSlot(GetSlot(folder, slot));
            if (!IsOurs(found))
                continue;
            has_any = true;
            if (!has_code)
                is_32_bit = found == Slot_Ours32 || found == Slot_OldOurs32;
            is_right &= found == (is_32_bit ? Slot_Ours32 : Slot_Ours);
        }
        if (has_any ? !is_right : adds && has_code)
        {
            const std::string error = AddTo(folder, is_32_bit);
            count += error.empty();
            static bool was_logged;
            if (!error.empty() && !was_logged)
            {
                was_logged = true;
                Overlay_Log("%s", error.c_str());
            }
        }
    }
    return count;
}

static int RemoveFromFlow()
{
    DIR* folder = opendir(FlowFolder);
    int count = 0;
    while (const dirent* entry = folder != nullptr ? readdir(folder) : nullptr)
    {
        const std::string home = std::string(FlowFolder) + '/' + entry->d_name;
        if (strlen(entry->d_name) != 16)
            continue;
        std::vector<std::string> paths = { home + "/mods/Code/talnx2.nxh" };
        DIR* sets = opendir((home + "/modsets").c_str());
        while (const dirent* set = sets != nullptr ? readdir(sets) : nullptr)
            paths.push_back(home + "/modsets/" + set->d_name + "/Code/talnx2.nxh");
        if (sets != nullptr)
            closedir(sets);
        int removed = 0;
        for (const std::string& path : paths)
            removed += remove(path.c_str()) == 0;
        count += removed != 0;
    }
    if (folder != nullptr)
        closedir(folder);
    if (count != 0)
        fsdevCommitDevice("sdmc");
    return count;
}

int Install_RemoveAll()
{
    if (!Overlay_OpenSdCard())
        return -1;
    int games = RemoveFromFlow();
    // or they would get it again
    Install_SetAutomatic(false);
    bool ok = true;
    for (const std::string& folder : FindFolders())
    {
        const int count = RemoveFrom(folder);
        ok = ok && count >= 0;
        games += count > 0;
    }
    return ok ? games : -1;
}
