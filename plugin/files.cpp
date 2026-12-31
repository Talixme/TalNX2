#include "files.h"
#include "nx2-imgui/overlay.h"
#include <algorithm>
#include <ctype.h>
#include <dirent.h>
#include <map>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char CheatFolder[] = "/talnx2/cheats";
static constexpr char OldFolder[] = "/talnx2/trainers";
static constexpr char OwnFolder[] = "/talnx2/", OwnPlugin[] = "/kaihen/plugins/talnx2/talnx2.nso", LoosePlugin[] = "/kaihen/plugins/talnx2.nso"; // kaihen moves the second one into the folder
const char OverlayPath[] = "/switch/.overlays/talnx2.ovl"; // shows the menu in ultrahand
static constexpr char CheatType[] = ".tnx";
static constexpr size_t MaxCheatFile = 0x100000, MaxFiles = 10000, MaxTitle = 100;

static std::string OnCard(const std::string& path) { return "sdmc:" + path; }

static bool EndsWith(const std::string& text, const char* end)
{
    const size_t size = strlen(end);
    return text.size() >= size && strcasecmp(text.c_str() + text.size() - size, end) == 0;
}

std::string Files_GetField(const std::string& text, const std::string& name)
{
    for (size_t at = 0; at < text.size();)
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line == "[cheat]")
            break;
        if (line.compare(0, name.size() + 1, name + '=') == 0)
            return line.substr(name.size() + 1);
        at = end + 1;
    }
    return "";
}

static bool ReadFile(const std::string& path, std::string* out, size_t max)
{
    FILE* f = fopen(OnCard(path).c_str(), "rb");
    if (f == nullptr)
        return false;
    out->clear();
    char part[0x1000];
    while (out->size() < max)
    {
        const size_t size = fread(part, 1, std::min(sizeof(part), max - out->size()), f);
        if (size == 0)
            break;
        out->append(part, size);
    }
    const bool ok = ferror(f) == 0;
    fclose(f);
    return ok;
}

bool Files_Read(const std::string& path, std::string* out) { return ReadFile(path, out, MaxCheatFile); }

// the old one stays until the new one has its name
static bool Replace(const std::string& temporary, const std::string& target, const std::string& old, bool keeps_old)
{
    remove(old.c_str());
    const bool had_old = rename(target.c_str(), old.c_str()) == 0;
    const bool ok = rename(temporary.c_str(), target.c_str()) == 0;
    if (had_old && !ok)
        rename(old.c_str(), target.c_str());
    else if (had_old && !keeps_old)
        remove(old.c_str());
    return ok;
}

std::string Files_Save(const std::string& path, const std::string& text, bool keeps_old)
{
    mkdir(OnCard("/talnx2").c_str(), 0777);
    // the pc can send a file at the same time, with another one
    static Mutex lock;
    mutexLock(&lock);
    const std::string temporary = OnCard("/talnx2/save.tmp"), target = OnCard(path);
    mkdir(target.substr(0, target.rfind('/')).c_str(), 0777);
    bool ok = false;
    if (FILE* f = fopen(temporary.c_str(), "wb"); f != nullptr)
    {
        ok = fwrite(text.data(), 1, text.size(), f) == text.size();
        ok = fclose(f) == 0 && ok && Replace(temporary, target, target + ".bak", keeps_old);
        if (!ok)
            remove(temporary.c_str());
    }
    fsdevCommitDevice("sdmc");
    mutexUnlock(&lock);
    return ok ? "" : "Can't write to the SD card. Is it full?";
}

// ---- cheat files

static bool IsBuild(const std::string& text) { return text.size() == 16 && text.find_first_not_of("0123456789ABCDEF") == std::string::npos; }

static std::string ToUpper(std::string text)
{
    for (char& c : text)
        c = toupper((u8)c);
    return text;
}

std::string Files_GetName(const std::string& title, const std::string& build)
{
    std::string name;
    for (const char c : title)
        if ((u8)c >= ' ' && strchr("\\/:*?\"<>|", c) == nullptr)
            name += c;
    if (name.size() > MaxTitle)
    {
        // not in the middle of a letter
        size_t end = MaxTitle;
        while (end > 0 && ((u8)name[end] & 0xC0) == 0x80)
            end--;
        name.resize(end);
    }
    name.erase(name.find_last_not_of(" .") + 1);
    name.erase(0, name.find_first_not_of(" ."));
    return (name.empty() ? "Cheats" : name) + '_' + ToUpper(build) + CheatType;
}

std::string Files_GetBuild(const std::string& name)
{
    static constexpr size_t size = 1 + 16 + sizeof(CheatType) - 1;
    if (name.size() <= size || !EndsWith(name, CheatType) || name[name.size() - size] != '_')
        return "";
    const std::string build = ToUpper(name.substr(name.size() - size + 1, 16));
    return IsBuild(build) ? build : "";
}

static std::vector<std::string> ListFolder(const std::string& path)
{
    std::vector<std::string> names;
    DIR* folder = opendir(OnCard(path).c_str());
    if (folder == nullptr)
        return names;
    while (const dirent* entry = readdir(folder))
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0 && names.size() < MaxFiles)
            names.push_back(entry->d_name);
    closedir(folder);
    return names;
}

static u64 GetTime(const std::string& path)
{
    struct stat info = {};
    return stat(OnCard(path).c_str(), &info) == 0 ? info.st_mtime : 0;
}

static std::string InFolder(const std::string& name) { return std::string(CheatFolder) + '/' + name; }

static void SetAside(const std::string& name)
{
    const std::string path = OnCard(InFolder(name)), old = path + ".bak";
    remove(old.c_str());
    rename(path.c_str(), old.c_str());
}

static void MoveOld()
{
    const std::vector<std::string> names = ListFolder(OldFolder);
    for (const std::string& name : names)
    {
        const std::string target = OnCard(InFolder(name));
        Replace(OnCard(std::string(OldFolder) + '/' + name), target, target + ".bak", true);
    }
    rmdir(OnCard(OldFolder).c_str()); // stays if something is left
}

void Files_Tidy()
{
    if (!Overlay_OpenSdCard())
        return;
    static Mutex lock; // the menu's thread, the one for github and the pc's
    mutexLock(&lock);
    // so that it's there to put files into
    mkdir(OnCard("/talnx2").c_str(), 0777);
    mkdir(OnCard(CheatFolder).c_str(), 0777);
    MoveOld();
    std::map<std::string, std::string> files; // the name for each build
    std::vector<std::string> others;
    bool has_changed = false;
    const auto add = [&](const std::string& name, const std::string& build)
    {
        const auto [found, is_new] = files.emplace(build, name);
        if (is_new)
            return true;
        // the new one is the later one, also if they are from the same time
        const bool is_newer = GetTime(InFolder(name)) >= GetTime(InFolder(found->second));
        SetAside(is_newer ? found->second : name);
        if (is_newer)
            found->second = name;
        has_changed = true;
        return is_newer;
    };
    for (const std::string& name : ListFolder(CheatFolder))
        if (const std::string build = Files_GetBuild(name); !build.empty())
            add(name, build);
        else if (EndsWith(name, CheatType))
            others.push_back(name);
    // only these are opened
    for (const std::string& name : others)
    {
        std::string start;
        if (!ReadFile(InFolder(name), &start, 0x400))
            continue;
        const std::string build = ToUpper(Files_GetField(start, "build"));
        if (!IsBuild(build) || !add(name, build))
            continue;
        const std::string right = Files_GetName(Files_GetField(start, "title"), build);
        if (rename(OnCard(InFolder(name)).c_str(), OnCard(InFolder(right)).c_str()) == 0)
            files[build] = right;
        has_changed = true;
    }
    if (has_changed)
        fsdevCommitDevice("sdmc");
    mutexUnlock(&lock);
}

std::vector<CheatFile> Files_FindCheats(const std::string& build, int* others)
{
    std::vector<CheatFile> found;
    *others = 0;
    if (!Overlay_OpenSdCard())
        return found;
    Files_Tidy();
    const std::string wanted = ToUpper(build);
    for (const std::string& name : ListFolder(CheatFolder))
        if (!wanted.empty() && Files_GetBuild(name) == wanted)
            found.push_back({ name, name.substr(0, name.rfind('_')) });
        else if (EndsWith(name, CheatType))
            ++*others;
    return found;
}

std::string Files_SaveCheats(const std::string& text, std::string* name)
{
    const std::string build = ToUpper(Files_GetField(text, "build"));
    if (!IsBuild(build))
        return "It has no build ID";
    if (!Overlay_OpenSdCard())
        return "Can't open the SD card";
    *name = Files_GetName(Files_GetField(text, "title"), build);
    int others;
    const std::vector<CheatFile> old = Files_FindCheats(build, &others);
    if (const std::string error = Files_Save(InFolder(*name), text, true); !error.empty())
        return error;
    for (const CheatFile& file : old)
        if (strcasecmp(file.Name.c_str(), name->c_str()) != 0) // it's the same file for the sd card
            SetAside(file.Name);
    fsdevCommitDevice("sdmc");
    return "";
}

// ---- for the pc

static bool IsPlugin(const std::string& path) { return path == OwnPlugin || path == LoosePlugin || path == OverlayPath; }

bool Files_HasUltrahand()
{
    struct stat info;
    return Overlay_OpenSdCard() && stat(OnCard("/switch/.overlays/ovlmenu.ovl").c_str(), &info) == 0;
}

static std::string Check(const std::string& path, bool changes)
{
    if (path.empty() || path[0] != '/' || path.size() > 700 || path.find("..") != std::string::npos || path.find(':') != std::string::npos || path.find('\\') != std::string::npos)
        return "That isn't a path on the SD card. They start with /";
    // a wrong path must not be able to break the console's setup
    if (changes && path.compare(0, sizeof(OwnFolder) - 1, OwnFolder) != 0 && !IsPlugin(path))
        return "Files can only be changed in /talnx2, and the plugin itself";
    return Overlay_OpenSdCard() ? "" : "Can't open the SD card";
}

static std::string Quote(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
        if (c == '"' || c == '\\')
            (out += '\\') += c;
        else if ((u8)c >= 0x20)
            out += c;
    return out + '"';
}

std::string Files_List(const std::string& path, std::string* json)
{
    if (const std::string error = Check(path, false); !error.empty())
        return error;
    DIR* folder = opendir(OnCard(path).c_str());
    if (folder == nullptr)
        return "There is no folder " + path;
    *json = "[";
    int count = 0;
    while (const dirent* entry = readdir(folder))
    {
        const std::string name = entry->d_name;
        if (name == "." || name == "..")
            continue;
        if (++count > 1000)
            break;
        struct stat info = {};
        const bool is_known = stat(OnCard(path + (path.back() == '/' ? "" : "/") + name).c_str(), &info) == 0;
        *json += (count == 1 ? "" : ",") + ("{\"name\":" + Quote(name)) + ",\"folder\":" + (is_known && S_ISDIR(info.st_mode) ? "true" : "false") + ",\"size\":" + std::to_string(is_known ? (u64)info.st_size : 0) + '}';
    }
    closedir(folder);
    *json += ']';
    return "";
}

std::string Files_ReadPart(const std::string& path, u64 offset, void* out, u32 max_size, u32* size, u64* total)
{
    if (const std::string error = Check(path, false); !error.empty())
        return error;
    struct stat info = {};
    if (stat(OnCard(path).c_str(), &info) != 0 || S_ISDIR(info.st_mode))
        return "There is no file " + path;
    FILE* f = fopen(OnCard(path).c_str(), "rb");
    if (f == nullptr)
        return "Can't open " + path;
    *total = info.st_size;
    const bool ok = fseeko(f, offset, SEEK_SET) == 0;
    *size = ok ? fread(out, 1, max_size, f) : 0;
    const bool failed = !ok || ferror(f) != 0;
    fclose(f);
    return failed ? "Can't read " + path : "";
}

std::string Files_WritePart(const std::string& path, u64 offset, const void* data, u32 size, bool is_last)
{
    if (const std::string error = Check(path, true); !error.empty())
        return error;
    mkdir(OnCard("/talnx2").c_str(), 0777);
    for (size_t at = path.find('/', sizeof(OwnFolder)); !IsPlugin(path) && at != std::string::npos; at = path.find('/', at + 1))
        mkdir(OnCard(path.substr(0, at)).c_str(), 0777);
    const std::string temporary = OnCard("/talnx2/upload.tmp"), target = OnCard(path);
    FILE* f = fopen(temporary.c_str(), offset == 0 ? "wb" : "r+b");
    if (f == nullptr)
        return "Can't write to the SD card";
    bool ok = fseeko(f, 0, SEEK_END) == 0 && (u64)ftello(f) == offset && fwrite(data, 1, size, f) == size;
    ok = fclose(f) == 0 && ok;
    if (ok && is_last)
        ok = Replace(temporary, target, OnCard("/talnx2/upload.old"), false);
    fsdevCommitDevice("sdmc");
    if (!ok)
        remove(temporary.c_str());
    return ok ? "" : "Can't write " + path;
}

std::string Files_Delete(const std::string& path)
{
    if (const std::string error = Check(path, true); !error.empty())
        return error;
    if (IsPlugin(path))
        return "The plugin can only be replaced";
    const bool ok = remove(OnCard(path).c_str()) == 0;
    fsdevCommitDevice("sdmc");
    return ok ? "" : "Can't delete " + path;
}
