#include "online.h"
#include "files.h"
#include "http.h"
#include "install.h"
#include "nx2-imgui/overlay.h"
#include "server.h"
#include "trainer.h"
#include <algorithm>
#include <ctype.h>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <vector>

static constexpr char ListUrl[] = "https://api.github.com/repos/Talixme/TalNX2/git/trees/main:Cheats";
static constexpr char FileUrl[] = "https://raw.githubusercontent.com/Talixme/TalNX2/main/Cheats/";
static constexpr char ReleaseUrl[] = "https://api.github.com/repos/Talixme/TalNX2/releases/latest";
static constexpr char PluginListUrl[] = "https://api.github.com/repos/Talixme/TalNX2/git/trees/"; // and the tag, and the folder
static constexpr char PluginUrl[] = "https://raw.githubusercontent.com/Talixme/TalNX2/";
static constexpr char PluginPath[] = "/kaihen/plugins/talnx2/talnx2.nso";
static constexpr char KnownPath[] = "/talnx2/github.txt"; // what is in the files, so that they aren't loaded again
static constexpr char ManualFlag[] = "sdmc:/talnx2/no-github.flag";
static constexpr size_t MaxFileSize = 0x100000, MaxKnownSize = 0x10000, MaxFiles = 10000, MaxOthers = 4, MaxLoads = 300;

struct OnlineFile
{
    std::string Name, Hash; // git's hash
};

struct KnownFile
{
    std::string Hash, Build;
    bool        HasMore = false; // files from before 1.11 only have the first two
    u64         Game = 0;
    u32         Count = 0, All = 0; // cheats that can work in other versions
    std::string Version, Title;
};

enum class Task { Cheats, FindUpdate, Update };

static Mutex      g_Lock;
static OnlineView g_View;
static UpdateView g_Update;
static std::string g_NewFile;
static u32        g_Generation; // results of an older one don't count

// only the thread uses this until it's done
static struct
{
    Thread            Handle;
    bool              IsStarted;
    std::atomic<bool> IsDone;
    Task              Kind;
    std::string       Build, Error, Name, Other;
    u64               Title;
    bool              Updates;
    u32               Generation;
} g_Work;
static HttpDownload* g_Download; // with the lock

// ---- what github has

// sha1 of the size and the data, like git names a file
std::string Online_GetHash(const std::string& data)
{
    const std::string head = "blob " + std::to_string(data.size()) + '\0';
    const size_t size = head.size() + data.size(), padded = (size + 9 + 63) / 64 * 64;
    const u64 bits = size * 8;
    // without a copy, the plugin itself is large
    const auto get = [&](size_t at) -> u32
    {
        if (at < head.size())
            return (u8)head[at];
        if (at < size)
            return (u8)data[at - head.size()];
        return at == size ? 0x80 : at >= padded - 8 ? (u8)(bits >> 8 * (padded - 1 - at)) : 0;
    };
    u32 hash[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    const auto rotate = [](u32 value, int count) { return value << count | value >> (32 - count); };
    for (size_t at = 0; at < padded; at += 64)
    {
        u32 words[80];
        for (int i = 0; i < 80; i++)
            words[i] = i < 16 ? get(at + i * 4) << 24 | get(at + i * 4 + 1) << 16 | get(at + i * 4 + 2) << 8 | get(at + i * 4 + 3)
                              : rotate(words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);
        u32 a = hash[0], b = hash[1], c = hash[2], d = hash[3], e = hash[4];
        for (int i = 0; i < 80; i++)
        {
            const u32 mixed = i < 20 ? ((b & c) | (~b & d)) + 0x5A827999 : i < 40 ? (b ^ c ^ d) + 0x6ED9EBA1 : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC : (b ^ c ^ d) + 0xCA62C1D6;
            const u32 next = rotate(a, 5) + mixed + e + words[i];
            e = d; d = c; c = rotate(b, 30); b = a; a = next;
        }
        hash[0] += a; hash[1] += b; hash[2] += c; hash[3] += d; hash[4] += e;
    }
    char out[41];
    snprintf(out, sizeof(out), "%08x%08x%08x%08x%08x", hash[0], hash[1], hash[2], hash[3], hash[4]);
    return out;
}

// the text after a key, from here on. a quote in a text has a \ before it, so this only finds real keys
static std::string GetText(const std::string& json, const std::string& key, size_t* at)
{
    for (const std::string name = '"' + key + '"'; (*at = json.find(name, *at)) != std::string::npos;)
    {
        *at += name.size();
        const size_t colon = json.find_first_not_of(" \t\r\n", *at);
        if (colon == std::string::npos || json[colon] != ':')
            continue;
        const size_t start = json.find_first_not_of(" \t\r\n", colon + 1);
        if (start == std::string::npos || json[start] != '"')
            continue;
        const size_t end = json.find('"', start + 1);
        if (end == std::string::npos)
            break;
        *at = end;
        return json.substr(start + 1, end - start - 1);
    }
    *at = std::string::npos;
    return "";
}

static bool IsHash(const std::string& text) { return text.size() == 40 && text.find_first_not_of("0123456789abcdef") == std::string::npos; }

static std::vector<OnlineFile> ParseList(const std::string& json)
{
    std::vector<OnlineFile> files;
    for (size_t at = 0; files.size() < MaxFiles;)
    {
        const std::string name = GetText(json, "path", &at);
        if (at == std::string::npos)
            break;
        size_t hash_at = at;
        const std::string hash = GetText(json, "sha", &hash_at);
        // nothing that could leave the folder, or that the sd card can't have as a name
        if (name.size() > 4 && name.size() < 200 && name[0] != '.' && strcasecmp(name.c_str() + name.size() - 4, ".tnx") == 0 &&
            name.find_first_of("\\/:*?\"<>|") == std::string::npos && IsHash(hash))
            files.push_back({ name, hash });
    }
    return files;
}

size_t Online_CountFiles(const std::string& json) { return ParseList(json).size(); }

static std::string EncodeName(const std::string& name)
{
    std::string out;
    for (const char c : name)
    {
        char text[4] = { c };
        if (!isalnum((u8)c) && strchr("-_.~", c) == nullptr)
            snprintf(text, sizeof(text), "%%%02X", (u8)c);
        out += text;
    }
    return out;
}

// ---- in the thread

static bool Fail(const std::string& text)
{
    g_Work.Error = text;
    return false;
}

static bool Load(const std::string& url, std::string* out)
{
    const auto download = std::make_unique<HttpDownload>();
    download->Url = url;
    mutexLock(&g_Lock);
    const bool is_wanted = g_Work.Kind != Task::Cheats || g_Generation == g_Work.Generation;
    if (is_wanted && g_Work.Kind == Task::Cheats) // another game only stops those
        g_Download = download.get();
    mutexUnlock(&g_Lock);
    const bool ok = is_wanted && Http_Get(download.get());
    mutexLock(&g_Lock);
    g_Download = nullptr;
    mutexUnlock(&g_Lock);
    *out = std::move(download->Body);
    return ok || Fail(download->Error);
}

static std::vector<KnownFile> ReadKnown()
{
    std::vector<KnownFile> known;
    std::string text;
    if (!Files_Read(KnownPath, &text) || text.size() > MaxKnownSize)
        return known;
    for (size_t at = 0; at < text.size();)
    {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at);
        if (line.size() > 41 && line[40] == ' ' && IsHash(line.substr(0, 40)))
        {
            // the build|game|count|all|version|title
            std::string parts[6], rest = line.substr(41);
            int count = 0;
            for (size_t bar; count < 5 && (bar = rest.find('|')) != std::string::npos; rest.erase(0, bar + 1))
                parts[count++] = rest.substr(0, bar);
            parts[count] = rest;
            known.push_back({ line.substr(0, 40), parts[0], count == 5, strtoull(parts[1].c_str(), nullptr, 16), (u32)atoi(parts[2].c_str()), (u32)atoi(parts[3].c_str()), parts[4], parts[5] });
        }
        at = end + 1;
    }
    return known;
}

// only what github still has, so that it doesn't grow forever
static void SaveKnown(const std::vector<KnownFile>& known, const std::vector<OnlineFile>& files)
{
    std::string text;
    for (const KnownFile& entry : known)
        for (const OnlineFile& file : files)
            if (file.Hash == entry.Hash)
            {
                text += entry.Hash + ' ' + entry.Build;
                if (entry.HasMore)
                {
                    char numbers[48];
                    snprintf(numbers, sizeof(numbers), "|%016lX|%u|%u|", (unsigned long)entry.Game, entry.Count, entry.All);
                    text += numbers + entry.Version + '|' + entry.Title;
                }
                text += '\n';
                break;
            }
    Files_Save(KnownPath, text, false);
}

static bool LoadFile(const OnlineFile& file, std::string* out)
{
    if (!Load(FileUrl + EncodeName(file.Name), out))
        return false;
    // github's servers can have the old one for some minutes after a change
    if (out->size() > MaxFileSize || Online_GetHash(*out) != file.Hash)
        return Fail("GitHub still changes this file. Try again in 5 minutes");
    return true;
}

static KnownFile GetKnown(const std::string& hash, const std::string& text)
{
    KnownFile entry = { hash, Files_GetField(text, "build"), true, strtoull(Files_GetField(text, "game").c_str(), nullptr, 16) };
    entry.Count = Trainer_CountPortable(text, &entry.All);
    entry.Version = Files_GetField(text, "version").substr(0, 40);
    entry.Title = Files_GetField(text, "title").substr(0, 100);
    std::erase(entry.Build, '|');
    std::erase(entry.Version, '|');
    return entry;
}

// "Game: Part" and "Game - Part" are the same
static std::string GetPlainName(const std::string& name)
{
    std::string out;
    for (const char c : name)
        if (isalnum((u8)c))
            out += tolower((u8)c);
    static constexpr char edition[] = "nintendoswitch2edition";
    if (const size_t at = out.find(edition); at != std::string::npos && at != 0)
        out.erase(at, sizeof(edition) - 1);
    return out;
}

// switch 2 editions have other digits at the start and the end. other regions can have their own id, but not another name
static bool IsSameGame(const KnownFile& entry)
{
    static constexpr u64 mask = 0x00FFFFFFFFFFE000;
    if (entry.Game != 0 && (entry.Game & mask) == (g_Work.Title & mask))
        return true;
    const std::string name = GetPlainName(g_Work.Name);
    return name.size() > 2 && name == GetPlainName(entry.Title);
}

// each file is only loaded once, they are small
static void FindOthers(const std::vector<OnlineFile>& files, std::vector<KnownFile>* known, OnlineView* view)
{
    bool is_new = false;
    size_t loads = 0;
    for (const OnlineFile& file : files)
    {
        auto entry = std::find_if(known->begin(), known->end(), [&](const KnownFile& entry) { return entry.Hash == file.Hash; });
        if (entry == known->end() || !entry->HasMore)
        {
            std::string text;
            if (loads++ == MaxLoads)
                break;
            if (!LoadFile(file, &text))
            {
                // without a network the rest fails too. one that github still changes is there the next time
                if (text.empty())
                    break;
                continue;
            }
            if (entry != known->end())
                known->erase(entry);
            known->push_back(GetKnown(file.Hash, text));
            entry = known->end() - 1;
            is_new = true;
        }
        if (entry->Count > 0 && IsSameGame(*entry) && strcasecmp(entry->Build.c_str(), g_Work.Build.c_str()) != 0)
            view->Others.push_back({ file.Name, entry->Title, entry->Version, entry->Build, entry->Count, entry->All });
    }
    g_Work.Error.clear(); // it's only an offer
    if (is_new)
        SaveKnown(*known, files);
    std::stable_sort(view->Others.begin(), view->Others.end(), [](const OtherCheats& a, const OtherCheats& b) { return a.Count > b.Count; });
    if (view->Others.size() > MaxOthers)
        view->Others.resize(MaxOthers);
}

// the file belongs to this version then, and says where it's from. see TrainerView::From
static std::string ChangeBuild(const std::string& text, const std::string& build)
{
    const size_t start = text.compare(0, 6, "build=") == 0 ? 0 : text.find("\nbuild=") + 1, end = std::min(text.find_first_of("\r\n", start), text.size());
    return text.substr(0, start) + "build=" + build + "\nfrom=" + text.substr(start + 6, end - start - 6) + text.substr(end);
}

static bool SaveFile(const std::string& text)
{
    mutexLock(&g_Lock);
    const bool is_wanted = g_Generation == g_Work.Generation;
    mutexUnlock(&g_Lock);
    if (!is_wanted)
        return false;
    std::string name;
    if (const std::string error = Files_SaveCheats(text, &name); !error.empty())
        return Fail(error);
    mutexLock(&g_Lock);
    g_NewFile = name;
    mutexUnlock(&g_Lock);
    return true;
}

static bool GetOther(const std::vector<OnlineFile>& files, OnlineView* view)
{
    std::string text;
    for (const OnlineFile& file : files)
        if (file.Name == g_Work.Other)
        {
            if (!LoadFile(file, &text))
                return false;
            if (u32 all; Trainer_CountPortable(text, &all) == 0 || Files_GetField(text, "build").empty())
                return Fail("This file has no cheats for other versions");
            view->State = OnlineState::Missing; // the right ones are
            return SaveFile(ChangeBuild(text, g_Work.Build));
        }
    return Fail("GitHub doesn't have this file anymore");
}

static bool Work(OnlineView* view)
{
    if (!Overlay_OpenSdCard())
        return Fail("Can't open the SD card");
    std::string json;
    if (!Load(ListUrl, &json))
        return false;
    const std::vector<OnlineFile> files = ParseList(json);
    if (files.empty())
        return Fail("GitHub sent an answer that isn't valid");
    if (!g_Work.Other.empty())
        return GetOther(files, view);

    std::vector<KnownFile> known = ReadKnown();
    const auto find_build = [&](const std::string& hash) -> const KnownFile*
    {
        for (const KnownFile& entry : known)
            if (entry.Hash == hash)
                return &entry;
        return nullptr;
    };
    const OnlineFile* found = nullptr;
    std::string text;
    for (const OnlineFile& file : files)
        if (found == nullptr && Files_GetBuild(file.Name) == g_Work.Build)
            found = &file;
    for (const OnlineFile& file : files)
        if (const KnownFile* entry = found == nullptr ? find_build(file.Hash) : nullptr; entry != nullptr && strcasecmp(entry->Build.c_str(), g_Work.Build.c_str()) == 0)
            found = &file;
    bool is_new = false;
    std::string changing;
    for (const OnlineFile& file : files)
    {
        if (found != nullptr)
            break;
        if (!Files_GetBuild(file.Name).empty() || find_build(file.Hash) != nullptr)
            continue;
        if (!LoadFile(file, &text))
        {
            if (text.empty())
                break;
            // it can be for another game, so the others come first
            changing = g_Work.Error;
            g_Work.Error.clear();
            continue;
        }
        known.push_back(GetKnown(file.Hash, text));
        const std::string build = known.back().Build;
        is_new = true;
        if (strcasecmp(build.c_str(), g_Work.Build.c_str()) == 0)
            found = &file;
        else
            text.clear();
    }
    if (is_new)
        SaveKnown(known, files);
    if (!g_Work.Error.empty())
        return false;
    if (found == nullptr && !changing.empty())
        return Fail(changing);
    if (found == nullptr)
    {
        view->State = OnlineState::Missing;
        if (int others; Files_FindCheats(g_Work.Build, &others).empty())
            FindOthers(files, &known, view);
        return true;
    }
    view->File = found->Name;

    int others;
    const std::vector<CheatFile> local = Files_FindCheats(g_Work.Build, &others);
    for (const CheatFile& file : local)
        if (std::string own; Files_Read(std::string(CheatFolder) + '/' + file.Name, &own) && Online_GetHash(own) == found->Hash)
        {
            view->State = OnlineState::Same;
            return true;
        }
    if (!local.empty() && !g_Work.Updates)
    {
        view->State = OnlineState::Changed;
        return true;
    }
    if (text.empty() && !LoadFile(*found, &text))
        return false;
    if (strcasecmp(Files_GetField(text, "build").c_str(), g_Work.Build.c_str()) != 0)
        return Fail("The file on GitHub is for another version than its name says");
    view->State = OnlineState::Same;
    return SaveFile(text);
}

static std::vector<int> GetNumbers(const std::string& version)
{
    std::vector<int> numbers;
    for (size_t at = 0; at < version.size() && numbers.size() < 4; at++)
        if (isdigit((u8)version[at]))
        {
            numbers.push_back(atoi(version.c_str() + at));
            at = std::min(version.find('.', at), version.size() - 1);
        }
    numbers.resize(4);
    return numbers;
}

bool Online_IsNewer(const std::string& version, const std::string& than) { return GetNumbers(version) > GetNumbers(than); }

static void SetUpdate(UpdateState state, const std::string& version, const std::string& error = "")
{
    mutexLock(&g_Lock);
    g_Update = { state, version, error };
    mutexUnlock(&g_Lock);
}

// before it knows the newest version
static void SetError()
{
    const UpdateView before = Online_GetUpdate();
    if (g_Work.Kind == Task::Update)
        SetUpdate(UpdateState::Failed, before.Version, g_Work.Error);
    else if (before.State != UpdateState::Newer && before.State != UpdateState::Failed) // that one is still there
        SetUpdate(UpdateState::Unknown, "", g_Work.Error);
}

// the name of the newest release, like v1.8.1. it becomes a part of addresses
static bool FindRelease(std::string* tag)
{
    std::string json;
    if (!Load(ReleaseUrl, &json))
        return false;
    size_t at = 0;
    *tag = GetText(json, "tag_name", &at);
    if (tag->size() < 2 || tag->size() > 20 || (*tag)[0] != 'v' || !isdigit((u8)(*tag)[1]) || tag->find_first_not_of("0123456789.", 1) != std::string::npos)
        return Fail("GitHub sent an answer that isn't valid");
    return true;
}

// a file of the plugin at this path on the sd card
static bool LoadPart(const std::string& tag, const std::string& path, std::string* out)
{
    const size_t slash = path.rfind('/');
    std::string json;
    if (!Load(PluginListUrl + tag + ":SD" + path.substr(0, slash), &json))
        return false;
    std::string hash;
    for (size_t at = 0; hash.empty();)
    {
        const std::string name = GetText(json, "path", &at);
        if (at == std::string::npos)
            break;
        if (size_t hash_at = at; name == path.substr(slash + 1))
            hash = GetText(json, "sha", &hash_at);
    }
    if (!IsHash(hash))
        return Fail("This version has no plugin on GitHub");
    if (!Load(PluginUrl + tag + "/SD" + path, out))
        return false;
    if (Online_GetHash(*out) != hash)
        return Fail("The plugin didn't arrive as it is on GitHub. Try again");
    return true;
}

static bool IsPlugin(const std::string& data) { return data.compare(0, 4, "NSO0") == 0; }
// ultrahand only opens files that end like this
static bool IsOverlay(const std::string& data) { return data.size() > 0x100 && data.compare(0x10, 4, "NRO0") == 0 && data.ends_with("ULTR2"); }

static void UpdateThread()
{
    std::string tag, plugin, overlay;
    const bool installs = g_Work.Kind == Task::Update;
    if (!FindRelease(&tag))
    {
        Overlay_Log("can't look for a new version: %s", g_Work.Error.c_str());
        return SetError();
    }
    const std::string version = tag.substr(1);
    if (!Online_IsNewer(version, AppVersion))
        return SetUpdate(UpdateState::Same, version);
    if (!installs)
        return SetUpdate(UpdateState::Newer, version);
    if (!Overlay_OpenSdCard())
        Fail("Can't open the SD card");
    else if (LoadPart(tag, PluginPath, &plugin) && (!Files_HasUltrahand() || LoadPart(tag, OverlayPath, &overlay)))
    {
        if (!IsPlugin(plugin) || (!overlay.empty() && !IsOverlay(overlay)))
            Fail("This version isn't valid on GitHub");
        else
            g_Work.Error = Files_Save(PluginPath, plugin, false);
        // the menu works with an older one too, so this doesn't stop the update
        if (g_Work.Error.empty() && !overlay.empty())
            if (const std::string error = Files_Save(OverlayPath, overlay, false); !error.empty())
                Overlay_Log("the overlay for ultrahand is still the old one: %s", error.c_str());
    }
    if (!g_Work.Error.empty())
        return SetUpdate(UpdateState::Failed, version, g_Work.Error);
    SetUpdate(UpdateState::Restarts, version);
    Overlay_Log("starts version %s", version.c_str());
    Server_RestartPlugin();
    // it only comes back if that didn't work
    SetUpdate(UpdateState::Failed, version, "The new version is on the SD card. Press Reload kaiHEN to start it");
}

static void WorkThread(void*)
{
    OnlineView view = { .Build = g_Work.Build };
    // the server has the sockets already
    if (const Result rc = sslInitialize(1); R_FAILED(rc))
    {
        Overlay_Log("can't use ssl: 0x%x", rc);
        Fail("Can't use the network");
        view.State = OnlineState::Failed;
    }
    else
    {
        if (g_Work.Kind != Task::Cheats)
            UpdateThread();
        else if (!Work(&view))
            view.State = OnlineState::Failed;
        sslExit();
    }
    if (g_Work.Kind != Task::Cheats)
    {
        if (view.State == OnlineState::Failed)
            SetError();
        g_Work.IsDone = true;
        return;
    }
    view.Error = g_Work.Error;
    mutexLock(&g_Lock);
    if (g_Generation == g_Work.Generation)
        g_View = view;
    mutexUnlock(&g_Lock);
    g_Work.IsDone = true;
}

// ---- for the others

// false if it's still busy with something
static bool IsFree()
{
    if (g_Work.IsStarted)
    {
        if (!g_Work.IsDone)
            return false;
        threadWaitForExit(&g_Work.Handle);
        threadClose(&g_Work.Handle);
        g_Work.IsStarted = false;
    }
    return true;
}

static bool StartThread(Task kind)
{
    g_Work.Kind = kind;
    g_Work.Error.clear();
    g_Work.IsDone = false;
    Result rc = threadCreate(&g_Work.Handle, WorkThread, nullptr, nullptr, 0x20000, 0x2C, -2);
    if (R_SUCCEEDED(rc))
    {
        rc = threadStart(&g_Work.Handle);
        if (R_FAILED(rc))
            threadClose(&g_Work.Handle);
    }
    return g_Work.IsStarted = R_SUCCEEDED(rc);
}

bool Online_StartUpdate(bool installs)
{
    if (!IsFree())
        return false;
    const std::string version = Online_GetUpdate().Version;
    if (installs)
        SetUpdate(UpdateState::Busy, version);
    if (!StartThread(installs ? Task::Update : Task::FindUpdate) && installs)
        SetUpdate(UpdateState::Failed, version, "There isn't enough memory");
    return true;
}

UpdateView Online_GetUpdate()
{
    mutexLock(&g_Lock);
    const UpdateView view = g_Update;
    mutexUnlock(&g_Lock);
    return view;
}

bool Online_Start(const std::string& build, bool updates, u64 title, const std::string& name, const std::string& other)
{
    if (!IsFree())
        return false;
    g_Work.Build = build;
    g_Work.Updates = updates;
    g_Work.Title = title;
    g_Work.Name = name;
    g_Work.Other = other;
    mutexLock(&g_Lock);
    g_Work.Generation = ++g_Generation;
    g_View = { .State = OnlineState::Busy, .Build = build };
    mutexUnlock(&g_Lock);
    if (!StartThread(Task::Cheats))
    {
        mutexLock(&g_Lock);
        g_View = { .State = OnlineState::Failed, .Build = build, .Error = "There isn't enough memory" };
        mutexUnlock(&g_Lock);
    }
    return true;
}

OnlineView Online_Get()
{
    mutexLock(&g_Lock);
    const OnlineView view = g_View;
    mutexUnlock(&g_Lock);
    return view;
}

bool Online_TakeFile(std::string* name)
{
    mutexLock(&g_Lock);
    *name = std::move(g_NewFile);
    g_NewFile.clear();
    mutexUnlock(&g_Lock);
    return !name->empty();
}

void Online_Reset()
{
    mutexLock(&g_Lock);
    g_Generation++;
    g_View = {};
    g_NewFile.clear();
    if (g_Download != nullptr)
        Http_Cancel(g_Download);
    mutexUnlock(&g_Lock);
}

bool Online_IsAutomatic()
{
    struct stat info;
    return Overlay_OpenSdCard() && stat(ManualFlag, &info) != 0;
}

void Online_SetAutomatic(bool is_on)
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
