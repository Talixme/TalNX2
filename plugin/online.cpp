#include "online.h"
#include "files.h"
#include "http.h"
#include "nx2-imgui/overlay.h"
#include <algorithm>
#include <ctype.h>
#include <memory>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <vector>

static constexpr char ListUrl[] = "https://api.github.com/repos/Talixme/TalNX2/git/trees/main:Cheats";
static constexpr char FileUrl[] = "https://raw.githubusercontent.com/Talixme/TalNX2/main/Cheats/";
static constexpr char KnownPath[] = "/talnx2/github.txt"; // the version of files whose name doesn't have it, so that they aren't loaded again
static constexpr char ManualFlag[] = "sdmc:/talnx2/no-github.flag";
static constexpr size_t MaxFileSize = 0x100000, MaxKnownSize = 0x10000, MaxFiles = 10000;

struct OnlineFile
{
    std::string Name, Hash; // git's hash
};

struct KnownFile
{
    std::string Hash, Build;
};

static Mutex      g_Lock;
static OnlineView g_View;
static std::string g_NewFile;
static u32        g_Generation; // results of an older one don't count

// only the thread uses this until it's done
static struct
{
    Thread            Handle;
    bool              IsStarted;
    std::atomic<bool> IsDone;
    std::string       Build, Error;
    bool              Updates;
    u32               Generation;
} g_Work;
static HttpDownload* g_Download; // with the lock

// ---- what github has

// sha1 of the size and the data, like git names a file
std::string Online_GetHash(const std::string& data)
{
    std::string text = "blob " + std::to_string(data.size()) + '\0' + data;
    const u64 bits = text.size() * 8;
    text += (char)0x80;
    while (text.size() % 64 != 56)
        text += '\0';
    for (int i = 7; i >= 0; i--)
        text += (char)(bits >> 8 * i);
    u32 hash[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    const auto rotate = [](u32 value, int count) { return value << count | value >> (32 - count); };
    for (size_t at = 0; at < text.size(); at += 64)
    {
        u32 words[80];
        for (int i = 0; i < 80; i++)
            words[i] = i < 16 ? (u32)(u8)text[at + i * 4] << 24 | (u32)(u8)text[at + i * 4 + 1] << 16 | (u32)(u8)text[at + i * 4 + 2] << 8 | (u8)text[at + i * 4 + 3]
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
    const bool is_wanted = g_Generation == g_Work.Generation;
    if (is_wanted)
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
            known.push_back({ line.substr(0, 40), line.substr(41) });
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
                text += entry.Hash + ' ' + entry.Build + '\n';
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
        const std::string build = Files_GetField(text, "build");
        known.push_back({ file.Hash, build });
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
    mutexLock(&g_Lock);
    const bool is_wanted = g_Generation == g_Work.Generation;
    mutexUnlock(&g_Lock);
    if (!is_wanted)
        return false;
    std::string name;
    if (const std::string error = Files_SaveCheats(text, &name); !error.empty())
        return Fail(error);
    view->State = OnlineState::Same;
    mutexLock(&g_Lock);
    g_NewFile = name;
    mutexUnlock(&g_Lock);
    return true;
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
        if (!Work(&view))
            view.State = OnlineState::Failed;
        sslExit();
    }
    view.Error = g_Work.Error;
    mutexLock(&g_Lock);
    if (g_Generation == g_Work.Generation)
        g_View = view;
    mutexUnlock(&g_Lock);
    g_Work.IsDone = true;
}

// ---- for the others

bool Online_Start(const std::string& build, bool updates)
{
    if (g_Work.IsStarted)
    {
        if (!g_Work.IsDone)
            return false;
        threadWaitForExit(&g_Work.Handle);
        threadClose(&g_Work.Handle);
        g_Work.IsStarted = false;
    }
    g_Work.Build = build;
    g_Work.Updates = updates;
    g_Work.Error.clear();
    g_Work.IsDone = false;
    mutexLock(&g_Lock);
    g_Work.Generation = ++g_Generation;
    g_View = { .State = OnlineState::Busy, .Build = build };
    mutexUnlock(&g_Lock);
    Result rc = threadCreate(&g_Work.Handle, WorkThread, nullptr, nullptr, 0x20000, 0x2C, -2);
    if (R_SUCCEEDED(rc))
    {
        rc = threadStart(&g_Work.Handle);
        if (R_FAILED(rc))
            threadClose(&g_Work.Handle);
    }
    g_Work.IsStarted = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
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
