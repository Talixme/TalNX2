#include "files.h"
#include "nx2-imgui/overlay.h"
#include <algorithm>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

const char CheatFolder[] = "/talnx2/trainers";
static constexpr char OwnFolder[] = "/talnx2/", OwnPlugin[] = "/kaihen/plugins/talnx2/talnx2.nso", LoosePlugin[] = "/kaihen/plugins/talnx2.nso"; // kaihen moves the second one into the folder
static constexpr size_t MaxCheatFile = 0x100000;

static std::string OnCard(const std::string& path) { return "sdmc:" + path; }

static bool EndsWith(const std::string& text, const char* end)
{
    const size_t size = strlen(end);
    return text.size() >= size && strcasecmp(text.c_str() + text.size() - size, end) == 0;
}

static std::string GetField(const std::string& text, const std::string& name)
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

std::vector<CheatFile> Files_FindCheats(const std::string& build, int* others)
{
    std::vector<CheatFile> found;
    *others = 0;
    if (!Overlay_OpenSdCard())
        return found;
    // so that it's there to put files into
    mkdir(OnCard("/talnx2").c_str(), 0777);
    mkdir(OnCard(CheatFolder).c_str(), 0777);
    DIR* folder = opendir(OnCard(CheatFolder).c_str());
    if (folder == nullptr)
        return found;
    std::vector<std::string> names;
    while (const dirent* entry = readdir(folder))
        if (EndsWith(entry->d_name, ".tnx") && names.size() < 500)
            names.push_back(entry->d_name);
    closedir(folder);
    // the one that the pc sends is called like the version, and comes first
    std::sort(names.begin(), names.end(), [&](const std::string& a, const std::string& b)
    {
        const bool first_a = a == build + ".tnx", first_b = b == build + ".tnx";
        return first_a != first_b ? first_a : strcasecmp(a.c_str(), b.c_str()) < 0;
    });
    for (const std::string& name : names)
    {
        std::string start;
        if (ReadFile(std::string(CheatFolder) + '/' + name, &start, 0x400) && !build.empty() && strcasecmp(GetField(start, "build").c_str(), build.c_str()) == 0)
            found.push_back({ name, GetField(start, "title") });
        else
            ++*others;
    }
    return found;
}

// ---- for the pc

static bool IsPlugin(const std::string& path) { return path == OwnPlugin || path == LoosePlugin; }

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
    {
        // the old one stays until the new one has its name
        const std::string old = OnCard("/talnx2/upload.old");
        remove(old.c_str());
        const bool had_old = rename(target.c_str(), old.c_str()) == 0;
        ok = rename(temporary.c_str(), target.c_str()) == 0;
        if (had_old)
            ok ? (void)remove(old.c_str()) : (void)rename(old.c_str(), target.c_str());
    }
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
