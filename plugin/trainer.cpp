#include "trainer.h"
#include "engine.h"
#include <algorithm>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static constexpr char SaveNote[] = "CHANGES YOUR SAVE FOREVER";
static constexpr u32 FirstFreeze = 128, FirstCave = 64;

struct Site
{
    u64         Offset; // in the game's code
    std::string Pattern;
    s64         Delta;
};

enum ActionKind { Action_Patch, Action_Cave, Action_Freeze, Action_Once };

struct Action
{
    ActionKind            Kind;
    Site                  Where;
    std::vector<u8>       Off, On;       // patch
    u32                   Expected;      // cave
    std::vector<u32>      Words;
    std::vector<TalReloc> Relocs;        // targets are offsets
    std::vector<std::pair<u32, u32>> WordValues; // the word, and the value that goes there
    std::vector<u64> FirstValues; // of WordValues, from the first time it was on. the helper uses a cave again if it gets the same words
    TalFreeze             Chain;         // freeze, the base is an offset
    int                   Value;         // or -1 for the one in the chain
    u32                   Slot;          // of the freeze or cave
    u64                   Address = 0;   // once it was found
};

struct Cheat
{
    CheatView           View;
    std::vector<Action> Actions;
    bool                HasNewValue = false;
    bool                IsWaiting = false; // the game was paused. it's tried again until that works
    bool                IsPartly = false;  // some of it may be in the game, although it isn't applied
    bool                IsForeign = false; // for another version of the game
    u32                 ChangeId = 0;
};

static Mutex g_Lock;
static struct
{
    TrainerView        View;
    std::vector<Cheat> Cheats;
    u64                Pid;
} g_Trainer;

struct Locked
{
    Locked() { mutexLock(&g_Lock); }
    ~Locked() { mutexUnlock(&g_Lock); }
};

// ---- values

double ToDouble(u32 type, u64 bits)
{
    float f;
    double d;
    switch (type)
    {
    case TalType_U8:  return (u8)bits;
    case TalType_U16: return (u16)bits;
    case TalType_U32: return (u32)bits;
    case TalType_S8:  return (s8)bits;
    case TalType_S16: return (s16)bits;
    case TalType_S32: return (s32)bits;
    case TalType_S64: return (double)(s64)bits;
    case TalType_F32: memcpy(&f, &bits, 4); return f;
    case TalType_F64: memcpy(&d, &bits, 8); return d;
    default:          return (double)bits;
    }
}

u64 FromDouble(u32 type, double value)
{
    u64 bits = 0;
    const float f = value;
    if (type == TalType_F32)
        memcpy(&bits, &f, 4);
    else if (type == TalType_F64)
        memcpy(&bits, &value, 8);
    else
    {
        bits = value < 0 ? (u64)(s64)value : (u64)value;
        const u32 size = TalSizes[type];
        if (size < 8)
            bits &= (1ull << size * 8) - 1;
    }
    return bits;
}

std::string FormatValue(u32 type, u64 bits)
{
    char text[40];
    if (type == TalType_U64)
        snprintf(text, sizeof(text), "%lu", (unsigned long)bits);
    else if (type == TalType_S64)
        snprintf(text, sizeof(text), "%ld", (long)bits);
    else if (type >= TalType_F32)
        snprintf(text, sizeof(text), "%.6g", ToDouble(type, bits));
    else
        snprintf(text, sizeof(text), "%.0f", ToDouble(type, bits));
    return text;
}

// ---- reading the file

static std::vector<std::string> Split(const std::string& text, char separator)
{
    std::vector<std::string> parts(1);
    for (const char c : text)
        if (c == separator)
            parts.emplace_back();
        else
            parts.back() += c;
    return parts;
}

static bool ParseHex(const std::string& text, u64* out)
{
    if (text.empty())
        return false;
    const bool is_negative = text[0] == '-';
    char* end;
    *out = strtoull(text.c_str() + is_negative, &end, 16);
    if (is_negative)
        *out = -*out;
    return *end == 0 && end != text.c_str() + is_negative;
}

static bool ParseNumber(const std::string& text, double* out)
{
    char* end;
    *out = strtod(text.c_str(), &end);
    return end != text.c_str() && *end == 0 && isfinite(*out);
}

static bool ParseBytes(const std::string& text, std::vector<u8>* out)
{
    out->clear();
    for (size_t i = 0; i + 1 < text.size(); i += 2)
    {
        u64 value;
        if (!ParseHex(text.substr(i, 2), &value))
            return false;
        out->push_back(value);
    }
    return !text.empty() && text.size() % 2 == 0;
}

static bool ParseType(const std::string& text, u32* out)
{
    static constexpr const char* names[] = { "u8", "u16", "u32", "u64", "s8", "s16", "s32", "s64", "f32", "f64" };
    for (*out = 0; *out < TalType_COUNT; ++*out)
        if (text == names[*out])
            return true;
    return false;
}

// offset, or offset|pattern|delta
static bool ParseSite(const std::string& text, Site* out)
{
    const std::vector<std::string> parts = Split(text, '|');
    u64 delta = 0;
    if (!ParseHex(parts[0], &out->Offset) || (parts.size() != 1 && parts.size() != 3) || (parts.size() == 3 && !ParseHex(parts[2], &delta)))
        return false;
    out->Pattern = parts.size() == 3 ? parts[1] : "";
    out->Delta = delta;
    return true;
}

static bool ParseValue(const std::string& text, CheatValue* out)
{
    const std::vector<std::string> parts = Split(text, ';');
    double value;
    if (parts.size() != 5 || !ParseType(parts[1], &out->Type) || !ParseNumber(parts[3], &out->Min) || !ParseNumber(parts[4], &out->Max))
        return false;
    out->Name = parts[0];
    // whole numbers of 64 bits don't fit into a double
    if (out->Type == TalType_U64 || out->Type == TalType_S64)
        out->Bits = parts[2][0] == '-' ? (u64)strtoll(parts[2].c_str(), nullptr, 10) : strtoull(parts[2].c_str(), nullptr, 10);
    else if (ParseNumber(parts[2], &value))
        out->Bits = FromDouble(out->Type, value);
    else
        return false;
    out->Default = out->Bits;
    return true;
}

// 1:Super;2:Fire
static bool ParseNames(const std::string& text, CheatValue* value)
{
    for (const std::string& part : Split(text, ';'))
    {
        const size_t colon = part.find(':');
        double number;
        if (colon == std::string::npos || colon + 1 == part.size() || !ParseNumber(part.substr(0, colon), &number))
            return false;
        value->Names.push_back({ FromDouble(value->Type, number), part.substr(colon + 1) });
    }
    return true;
}

// notes are for all versions of this plugin. those before 1.9 only had them to warn, and to say what the numbers are
static void ReadNote(CheatView* cheat)
{
    std::string& note = cheat->Note;
    if (note.compare(0, sizeof(SaveNote) - 1, SaveNote) == 0)
    {
        cheat->ChangesSave = true;
        const size_t rest = note.find_first_not_of(". ", sizeof(SaveNote) - 1);
        note = rest == std::string::npos ? "" : note.substr(rest);
    }
    for (const CheatValue& value : cheat->Values)
        if (!value.Names.empty())
            if (const size_t at = note.find(FormatValue(value.Type, value.Names[0].Bits) + ' ' + value.Names[0].Name); at != std::string::npos && (at == 0 || note[at - 1] == ' '))
            {
                // up to the next sentence
                const size_t end = note.find(". ", at);
                note = note.substr(0, at) + (end == std::string::npos ? "" : note.substr(end + 2));
            }
    while (!note.empty() && note.back() == ' ')
        note.pop_back();
}

static bool ParsePatch(const std::string& text, Action* out)
{
    const std::vector<std::string> parts = Split(text, ';');
    out->Kind = Action_Patch;
    return parts.size() == 3 && ParseSite(parts[0], &out->Where) && ParseBytes(parts[1], &out->Off) && ParseBytes(parts[2], &out->On) &&
        out->Off.size() == out->On.size() && out->Off.size() <= 0x1000;
}

static bool ParseCave(const std::string& text, const Cheat& cheat, Action* out)
{
    const std::vector<std::string> parts = Split(text, ';');
    u64 expected;
    std::vector<u8> bytes;
    out->Kind = Action_Cave;
    if (parts.size() != 5 || !ParseSite(parts[0], &out->Where) || !ParseHex(parts[1], &expected) || !ParseBytes(parts[2], &bytes) || bytes.size() % 4 != 0 || bytes.size() > 0x4000)
        return false;
    out->Expected = expected;
    out->Words.resize(bytes.size() / 4);
    memcpy(out->Words.data(), bytes.data(), bytes.size());
    if (!parts[3].empty())
        for (const std::string& reloc : Split(parts[3], ','))
        {
            const std::vector<std::string> fields = Split(reloc, ':');
            u64 index, kind, target;
            if (fields.size() != 3 || !ParseHex(fields[0], &index) || !ParseHex(fields[1], &kind) || !ParseHex(fields[2], &target) || index >= out->Words.size() || kind > TalReloc_Return)
                return false;
            out->Relocs.push_back({ (u32)index, (u32)kind, target });
        }
    if (!parts[4].empty())
        for (const std::string& pair : Split(parts[4], ','))
        {
            const std::vector<std::string> fields = Split(pair, ':');
            u64 word, value;
            if (fields.size() != 2 || !ParseHex(fields[0], &word) || !ParseHex(fields[1], &value) || value >= cheat.View.Values.size() ||
                word + (TalSizes[cheat.View.Values[value].Type] == 8 ? 2 : 1) > out->Words.size())
                return false;
            out->WordValues.push_back({ word, value });
        }
    return true;
}

// offset;offsets;type;value, and the value can be @ and the number of one of the cheat's
static bool ParseChain(const std::string& text, const Cheat& cheat, Action* out)
{
    const std::vector<std::string> parts = Split(text, ';');
    TalFreeze& chain = out->Chain;
    chain = {};
    out->Value = -1;
    if (parts.size() != 4 || !ParseHex(parts[0], &out->Where.Offset) || !ParseType(parts[2], &chain.Type) || parts[3].empty())
        return false;
    if (!parts[1].empty())
        for (const std::string& offset : Split(parts[1], ','))
        {
            u64 value;
            if (chain.Depth == 8 || !ParseHex(offset, &value))
                return false;
            chain.Offsets[chain.Depth++] = (s32)value;
        }
    chain.IsOn = 1;
    if (parts[3][0] == '@')
    {
        u64 value;
        if (!ParseHex(parts[3].substr(1), &value) || value >= cheat.View.Values.size() || cheat.View.Values[value].Type != chain.Type)
            return false;
        out->Value = value;
        return true;
    }
    CheatValue value;
    if (!ParseValue("x;" + parts[2] + ';' + parts[3] + ";0;0", &value))
        return false;
    chain.Value = value.Bits;
    return true;
}

static std::string Parse(const std::string& text, TrainerView* view, std::vector<Cheat>* cheats)
{
    u32 freezes = 0, caves = 0;
    int number = 0;
    bool is_known = false;
    for (std::string line : Split(text, '\n'))
    {
        number++;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const std::string where = "Line " + std::to_string(number) + ": ";
        if (line == "[cheat]")
        {
            cheats->emplace_back();
            cheats->back().View.Parent = -1;
            cheats->back().View.IsOn = cheats->back().View.IsApplied = false;
            continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string::npos)
            return where + "no =";
        const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (cheats->empty())
        {
            if (key == "tnx")
                is_known = value == "1";
            else if (key == "title")
                view->Title = value;
            else if (key == "author")
                view->Author = value;
            else if (key == "build")
                view->BuildId = value;
            else if (key == "version")
                view->Version = value;
            else if (key == "from")
                view->From = value;
            continue;
        }
        if (!is_known)
            return "This isn't a trainer of this version";
        Cheat& cheat = cheats->back();
        Action action = {};
        bool ok = true, is_action = true;
        if (key == "patch")
            ok = ParsePatch(value, &action);
        else if (key == "cave")
        {
            ok = ParseCave(value, cheat, &action) && FirstCave + caves < TalCaveCount;
            action.Slot = FirstCave + caves++;
        }
        else if (key == "freeze" || key == "once")
        {
            ok = ParseChain(value, cheat, &action);
            action.Kind = key == "freeze" ? Action_Freeze : Action_Once;
            if (key == "freeze")
            {
                action.Slot = FirstFreeze + freezes++;
                ok = ok && action.Slot < TalFreezeCount;
            }
        }
        else
            is_action = false;
        if (is_action && ok)
            cheat.Actions.push_back(action);
        else if (key == "name")
            cheat.View.Name = value;
        else if (key == "group")
            cheat.View.Group = value;
        else if (key == "note")
            cheat.View.Note = value;
        else if (key == "parent")
        {
            char* end;
            cheat.View.Parent = strtol(value.c_str(), &end, 10);
            ok = *end == 0 && cheat.View.Parent >= -1 && cheat.View.Parent < (int)cheats->size() - 1;
        }
        else if (key == "value")
        {
            CheatValue parsed;
            ok = ParseValue(value, &parsed);
            cheat.View.Values.push_back(parsed);
        }
        else if (key == "names")
            ok = !cheat.View.Values.empty() && ParseNames(value, &cheat.View.Values.back());
        if (!ok)
            return where + "wrong " + key;
    }
    for (Cheat& cheat : *cheats)
        ReadNote(&cheat.View);
    return is_known ? "" : "This isn't a trainer of this version";
}

// the same number in the game's code means something else in another version
static bool IsPortable(const Cheat& cheat)
{
    for (const Action& action : cheat.Actions)
        if ((action.Kind != Action_Patch && action.Kind != Action_Cave) || action.Where.Pattern.empty() ||
            std::any_of(action.Relocs.begin(), action.Relocs.end(), [](const TalReloc& reloc) { return reloc.Kind == TalReloc_Branch; }))
            return false;
    return true;
}

// a switch inside of one that can't work goes too. returns how many
static u32 RemoveOthers(std::vector<Cheat>* cheats)
{
    std::vector<Cheat> left;
    std::vector<int> places;
    for (Cheat& cheat : *cheats)
    {
        const int parent = cheat.View.Parent;
        const bool stays = IsPortable(cheat) && (parent < 0 || places[parent] >= 0);
        places.push_back(stays ? (int)left.size() : -1);
        if (!stays)
            continue;
        cheat.IsForeign = true;
        cheat.View.Parent = parent < 0 ? -1 : places[parent];
        left.push_back(std::move(cheat));
    }
    const u32 count = cheats->size() - left.size();
    *cheats = std::move(left);
    return count;
}

u32 Trainer_CountPortable(const std::string& text, u32* all)
{
    TrainerView view;
    std::vector<Cheat> cheats;
    if (!Parse(text, &view, &cheats).empty())
        return *all = 0;
    *all = cheats.size();
    return *all - RemoveOthers(&cheats);
}

// ---- in the game

static std::string Fail(u32 error, u64 detail = 0)
{
    char text[96];
    if (error == TalError_CodeWrite || error == TalError_Mismatch)
        snprintf(text, sizeof(text), "%s: %lx", GetErrorText(error), (unsigned long)detail);
    else
        snprintf(text, sizeof(text), "%s", GetErrorText(error));
    return text;
}

// a paused game doesn't answer. only the thread of Trainer_Update uses it
static bool g_HasTimedOut;

static u32 Run(Command& command)
{
    const u32 error = Engine_Run(command);
    g_HasTimedOut |= error == TalError_Timeout;
    return error;
}

static u32 ReadCode(u64 address, void* out, u32 size)
{
    Command command = { .Op = TalOp_Read, .Args = { address, size }, .Output = out, .OutputSize = size };
    const u32 error = Run(command);
    return error != 0 ? error : command.Rets[1] != 0 ? (u32)TalError_Unreadable : 0;
}

static u32 WriteCode(u64 address, const std::vector<u8>& bytes, u64* detail)
{
    Command command = { .Op = TalOp_Write, .Args = { address, bytes.size() }, .Input = bytes.data(), .InputSize = (u32)bytes.size() };
    const u32 error = Run(command);
    *detail = command.Rets[0];
    return error;
}

// 0 if it's in no place, or in more than one
static u64 FindPattern(const std::string& pattern, const GameInfo& game)
{
    std::vector<u8> bytes, masks;
    for (size_t i = 0; i + 1 < pattern.size();)
    {
        if (pattern[i] == ' ')
        {
            i++;
            continue;
        }
        u64 value = 0;
        const bool is_any = pattern[i] == '?';
        if (!is_any && !ParseHex(pattern.substr(i, 2), &value))
            return 0;
        bytes.push_back(value);
        masks.push_back(is_any ? 0 : 0xFF);
        i += 2;
    }
    const u64 length = bytes.size();
    bytes.insert(bytes.end(), masks.begin(), masks.end());
    u64 found = 0;
    u32 count = 0;
    for (u64 address = game.Main; address < game.MainEnd;)
    {
        std::vector<u64> matches(TalOutputSize / 8);
        Command command = { .Op = TalOp_Pattern, .Args = { address, game.MainEnd, length, TalScan_Code }, .Input = bytes.data(), .InputSize = (u32)bytes.size(),
            .Output = matches.data(), .OutputSize = TalOutputSize };
        if (Run(command) != 0 || (command.Rets[0] <= address && command.Rets[1] == 0))
            return 0;
        address = command.Rets[0];
        if (command.Rets[1] != 0 && count == 0)
            found = matches[0];
        count += command.Rets[1];
    }
    return count == 1 ? found : 0;
}

// at the known place, or where the pattern is after an update of the game
static std::string FindSite(const Site& site, const std::vector<u8>& off, const std::vector<u8>& on, const GameInfo& game, bool is_foreign, u64* out)
{
    std::vector<u8> now(off.size());
    const auto is_right = [&](u64 address) { return ReadCode(address, now.data(), now.size()) == 0 && (now == off || now == on); };
    // only a place that is right may be written to later
    *out = 0;
    const u64 known = game.Main + site.Offset;
    // in another version a few bytes can be the same there by chance
    if (!is_foreign && is_right(known))
    {
        *out = known;
        return "";
    }
    if (g_HasTimedOut)
        return Fail(TalError_Timeout);
    if (site.Pattern.empty())
        return "The game's code is different";
    const u64 found = FindPattern(site.Pattern, game);
    if (found != 0 && is_right(found + site.Delta))
    {
        *out = found + site.Delta;
        return "";
    }
    return g_HasTimedOut ? Fail(TalError_Timeout) : "Pattern not found in this version";
}

static u32 GetWordSize(const CheatValue& v) { return TalSizes[v.Type] == 8 ? 8 : 4; }

// registers have at least 32 bits, so smaller negative numbers need all of them
static u64 GetWordBits(const CheatValue& v) { return v.Type == TalType_S8 || v.Type == TalType_S16 ? (u64)(s64)ToDouble(v.Type, v.Bits) : v.Bits; }

static std::string SetCaveValues(const Action& action, const Cheat& cheat)
{
    for (const auto& [word, value] : action.WordValues)
    {
        const CheatValue& v = cheat.View.Values[value];
        Command command = { .Op = TalOp_CaveSet, .Args = { action.Slot, word, GetWordBits(v), GetWordSize(v) } };
        if (const u32 error = Run(command); error != 0)
            return Fail(error, command.Rets[0]);
    }
    return "";
}

static std::string SetFreeze(const Action& action, const Cheat& cheat, const GameInfo& game, bool on)
{
    TalFreeze chain = action.Chain;
    chain.Base = game.Main + action.Where.Offset;
    chain.IsOn = on;
    if (action.Value >= 0)
        chain.Value = cheat.View.Values[action.Value].Bits;
    Command command = { .Op = TalOp_Freeze, .Args = { action.Slot }, .Input = &chain, .InputSize = sizeof(chain) };
    if (action.Kind == Action_Once)
    {
        command.Op = TalOp_Resolve;
        if (const u32 error = Run(command); error != 0)
            return Fail(error);
        if (command.Rets[0] == 0)
            return "The pointer isn't there right now";
        command = { .Op = TalOp_Write, .Args = { command.Rets[0], TalSizes[chain.Type] }, .Input = &chain.Value, .InputSize = 8 };
    }
    const u32 error = Run(command);
    return error != 0 ? Fail(error, command.Rets[0]) : "";
}

static std::string TurnOn(Action& action, const Cheat& cheat, const GameInfo& game)
{
    if (action.Kind == Action_Freeze || action.Kind == Action_Once)
        return SetFreeze(action, cheat, game, true);
    if (action.Kind == Action_Patch)
    {
        if (const std::string error = FindSite(action.Where, action.Off, action.On, game, cheat.IsForeign, &action.Address); !error.empty())
            return error;
        u64 detail;
        const u32 error = WriteCode(action.Address, action.On, &detail);
        return error != 0 ? Fail(error, detail) : "";
    }
    // it may still be there from before the plugin was restarted, or the game was paused
    Command stop = { .Op = TalOp_CaveOff, .Args = { action.Slot } };
    Run(stop);
    std::vector<u8> off(4);
    memcpy(off.data(), &action.Expected, 4);
    if (const std::string error = FindSite(action.Where, off, off, game, cheat.IsForeign, &action.Address); !error.empty())
        return error;
    std::vector<u8> input(action.Words.size() * 4 + action.Relocs.size() * sizeof(TalReloc));
    memcpy(input.data(), action.Words.data(), action.Words.size() * 4);
    // the game can run it before SetCaveValues, so it needs real values from the start
    if (action.FirstValues.empty())
        for (const auto& [word, value] : action.WordValues)
            action.FirstValues.push_back(GetWordBits(cheat.View.Values[value]));
    for (size_t i = 0; i < action.WordValues.size(); i++)
    {
        const auto& [word, value] = action.WordValues[i];
        const u32 size = GetWordSize(cheat.View.Values[value]);
        if (word * 4ull + size <= action.Words.size() * 4)
            memcpy(&input[word * 4], &action.FirstValues[i], size);
    }
    for (size_t i = 0; i < action.Relocs.size(); i++)
    {
        TalReloc reloc = action.Relocs[i];
        reloc.Target += game.Main;
        memcpy(&input[action.Words.size() * 4 + i * sizeof(reloc)], &reloc, sizeof(reloc));
    }
    Command command = { .Op = TalOp_CaveOn, .Args = { action.Slot, action.Address, action.Expected, action.Words.size(), action.Relocs.size() },
        .Input = input.data(), .InputSize = (u32)input.size() };
    if (const u32 error = Run(command); error != 0)
        return Fail(error, command.Rets[0]);
    return SetCaveValues(action, cheat);
}

static std::string TurnOff(const Action& action, const Cheat& cheat, const GameInfo& game)
{
    u64 detail = 0;
    u32 error = 0;
    if (action.Kind == Action_Freeze)
        return SetFreeze(action, cheat, game, false);
    if (action.Kind == Action_Patch && action.Address != 0)
        error = WriteCode(action.Address, action.Off, &detail);
    else if (action.Kind == Action_Cave)
    {
        Command command = { .Op = TalOp_CaveOff, .Args = { action.Slot } };
        error = Run(command);
        detail = command.Rets[0];
        if (error == TalError_NotOn)
            error = 0;
    }
    return error != 0 ? Fail(error, detail) : "";
}

static std::string Apply(Cheat& cheat, bool on, const GameInfo& game)
{
    std::string error;
    g_HasTimedOut = false;
    if (on && cheat.View.IsApplied) // only another value
    {
        for (const Action& action : cheat.Actions)
        {
            if (action.Kind == Action_Cave)
                error = SetCaveValues(action, cheat);
            else if (action.Kind == Action_Freeze || action.Kind == Action_Once)
                error = action.Value >= 0 ? SetFreeze(action, cheat, game, true) : "";
            if (!error.empty())
                return error;
        }
        return "";
    }
    if (on)
        for (size_t i = 0; i < cheat.Actions.size(); i++)
        {
            error = TurnOn(cheat.Actions[i], cheat, game);
            if (error.empty())
                continue;
            // half of a cheat could crash the game
            for (size_t j = 0; j <= i; j++)
                if (j < i || cheat.Actions[j].Kind == Action_Cave)
                    TurnOff(cheat.Actions[j], cheat, game);
            cheat.IsPartly = g_HasTimedOut;
            return error;
        }
    else
        for (size_t i = cheat.Actions.size(); i-- > 0;)
            if (const std::string failed = TurnOff(cheat.Actions[i], cheat, game); !failed.empty())
                error = failed;
    cheat.View.IsApplied = on || !error.empty();
    cheat.IsPartly = false;
    return error;
}

// ---- for the others

static bool IsWanted(size_t i)
{
    // all above it have to be on too
    for (int at = i; at >= 0; at = g_Trainer.Cheats[at].View.Parent)
        if (!g_Trainer.Cheats[at].View.IsOn)
            return false;
    return true;
}

TrainerView Trainer_Get()
{
    const Locked locked;
    TrainerView view = g_Trainer.View;
    for (const Cheat& cheat : g_Trainer.Cheats)
        view.Cheats.push_back(cheat.View);
    return view;
}

// ---- what was on the last time

static struct
{
    std::string              Build;
    std::vector<std::string> On;                              // names of cheats
    std::vector<std::pair<std::string, u64>> Values;          // the name of the cheat and value, only if it isn't the default
    std::vector<std::string> Running;                         // on in the game that is open now
    std::vector<std::string> Offered;                         // on in an earlier start, and not touched in this one
    bool                     IsNew;
} g_Last;

// two switches inside of others can have the same name. tabs aren't in names
static std::string GetKey(size_t index)
{
    std::string key;
    for (int at = index; at >= 0; at = g_Trainer.Cheats[at].View.Parent)
        key = g_Trainer.Cheats[at].View.Name + '\t' + key;
    return key;
}

static bool Contains(const std::vector<std::string>& list, const std::string& text) { return std::find(list.begin(), list.end(), text) != list.end(); }

static bool IsSameBuild(const std::string& a, const std::string& b) { return !a.empty() && strcasecmp(a.c_str(), b.c_str()) == 0; }

static void CountLast()
{
    u32 count = 0;
    for (size_t i = 0; IsSameBuild(g_Last.Build, g_Trainer.View.BuildId) && i < g_Trainer.Cheats.size(); i++)
        count += !g_Trainer.Cheats[i].View.IsOn && !g_Trainer.Cheats[i].View.ChangesSave && Contains(g_Last.Offered, GetKey(i));
    g_Trainer.View.LastCount = count;
}

// after each change of the user
static void Remember()
{
    if (g_Trainer.View.BuildId.empty())
        return;
    // cheats of another file for the same game stay in it
    const bool is_same = IsSameBuild(g_Last.Build, g_Trainer.View.BuildId);
    std::vector<std::string> on;
    std::vector<std::pair<std::string, u64>> values;
    std::vector<std::string> keys;
    for (size_t i = 0; i < g_Trainer.Cheats.size(); i++)
    {
        keys.push_back(GetKey(i));
        if (g_Trainer.Cheats[i].View.IsOn)
            on.push_back(GetKey(i));
        for (const CheatValue& value : g_Trainer.Cheats[i].View.Values)
        {
            keys.push_back(GetKey(i) + '\t' + value.Name);
            if (value.Bits != value.Default)
                values.push_back({ keys.back(), value.Bits });
        }
    }
    g_Last.Running = on;
    for (const std::string& key : g_Last.On)
        if (is_same && !Contains(on, key) && (!Contains(keys, key) || Contains(g_Last.Offered, key)))
            on.push_back(key);
    for (const auto& value : g_Last.Values)
        if (is_same && !Contains(keys, value.first))
            values.push_back(value);
    g_Last.Build = g_Trainer.View.BuildId;
    g_Last.On = on;
    g_Last.Values = values;
    g_Last.IsNew = true;
}

// for a file that was just loaded
static void UseLast()
{
    if (!IsSameBuild(g_Last.Build, g_Trainer.View.BuildId))
        return;
    for (size_t i = 0; i < g_Trainer.Cheats.size(); i++)
    {
        CheatView& cheat = g_Trainer.Cheats[i].View;
        cheat.IsOn = !cheat.ChangesSave && Contains(g_Last.Running, GetKey(i));
        for (CheatValue& value : cheat.Values)
            for (const auto& [key, bits] : g_Last.Values)
                if (key == GetKey(i) + '\t' + value.Name)
                {
                    // the file can have other limits now
                    const double number = ToDouble(value.Type, bits);
                    if (value.Min >= value.Max || (number >= value.Min && number <= value.Max))
                        value.Bits = bits;
                }
    }
    CountLast();
}

void Trainer_SetLast(const std::string& build, const std::string& text)
{
    const Locked locked;
    if (IsSameBuild(g_Last.Build, build))
        return;
    g_Last = { .Build = build };
    for (const std::string& line : Split(text, '\n'))
    {
        const size_t end = line.rfind('=');
        if (line.compare(0, 3, "on\t") == 0)
            g_Last.On.push_back(line.substr(3));
        else if (line.compare(0, 6, "value\t") == 0 && end != std::string::npos)
            g_Last.Values.push_back({ line.substr(6, end - 6), strtoull(line.c_str() + end + 1, nullptr, 16) });
    }
    g_Last.Offered = g_Last.On;
    CountLast();
}

bool Trainer_TakeLast(std::string* build, std::string* text)
{
    const Locked locked;
    if (!g_Last.IsNew)
        return false;
    g_Last.IsNew = false;
    *build = g_Last.Build;
    text->clear();
    for (const std::string& key : g_Last.On)
        *text += "on\t" + key + '\n';
    for (const auto& [key, bits] : g_Last.Values)
    {
        char number[24];
        snprintf(number, sizeof(number), "=%llx\n", (unsigned long long)bits);
        *text += "value\t" + key + number;
    }
    return true;
}

void Trainer_TurnOnLast()
{
    const Locked locked;
    if (!IsSameBuild(g_Last.Build, g_Trainer.View.BuildId))
        return;
    for (size_t i = 0; i < g_Trainer.Cheats.size(); i++)
        if (Cheat& cheat = g_Trainer.Cheats[i]; !cheat.View.IsOn && !cheat.View.ChangesSave && Contains(g_Last.Offered, GetKey(i)))
        {
            cheat.View.IsOn = true;
            cheat.View.Error.clear();
            cheat.IsWaiting = false;
            cheat.ChangeId++;
        }
    g_Last.Offered.clear();
    Remember();
    CountLast();
}

static std::vector<Cheat> g_Leaving; // of the file before. only the thread of Trainer_Update and g_Lock's owner use it

std::string Trainer_Load(const std::string& text)
{
    TrainerView view;
    std::vector<Cheat> cheats;
    const std::string error = Parse(text, &view, &cheats);
    if (!error.empty())
        return error;
    if (!view.From.empty())
        view.Hidden = RemoveOthers(&cheats);
    const Locked locked;
    for (const Cheat& cheat : g_Trainer.Cheats)
        if (cheat.View.IsApplied || cheat.IsPartly)
            g_Leaving.push_back(cheat);
    view.Generation = g_Trainer.View.Generation + 1;
    g_Trainer.View = view;
    g_Trainer.Cheats = std::move(cheats);
    UseLast();
    return "";
}

void Trainer_Unload()
{
    const Locked locked;
    for (const Cheat& cheat : g_Trainer.Cheats)
        if (cheat.View.IsApplied || cheat.IsPartly)
            g_Leaving.push_back(cheat);
    const u32 generation = g_Trainer.View.Generation + 1;
    g_Trainer.View = {};
    g_Trainer.View.Generation = generation;
    g_Trainer.Cheats.clear();
}

void Trainer_Forget()
{
    const Locked locked;
    g_Leaving.clear();
    g_Last.Running.clear();
    g_Last.Offered = g_Last.On;
    for (Cheat& cheat : g_Trainer.Cheats)
    {
        cheat.View.IsOn = cheat.View.IsApplied = cheat.HasNewValue = cheat.IsWaiting = cheat.IsPartly = false;
        cheat.View.Error.clear();
        for (Action& action : cheat.Actions)
            action.Address = 0;
    }
}

bool Trainer_SetOn(u32 index, bool on)
{
    const Locked locked;
    if (index >= g_Trainer.Cheats.size())
        return false;
    Cheat& cheat = g_Trainer.Cheats[index];
    cheat.View.IsOn = on;
    cheat.View.Error.clear();
    cheat.IsWaiting = false;
    cheat.ChangeId++;
    std::erase(g_Last.Offered, GetKey(index));
    Remember();
    CountLast();
    return true;
}

bool Trainer_SetValue(u32 index, u32 value, u64 bits)
{
    const Locked locked;
    if (index >= g_Trainer.Cheats.size() || value >= g_Trainer.Cheats[index].View.Values.size())
        return false;
    Cheat& cheat = g_Trainer.Cheats[index];
    CheatValue& v = cheat.View.Values[value];
    const double number = ToDouble(v.Type, bits);
    if (v.Min < v.Max)
        bits = number < v.Min ? FromDouble(v.Type, v.Min) : number > v.Max ? FromDouble(v.Type, v.Max) : bits;
    v.Bits = bits;
    cheat.HasNewValue = true;
    cheat.ChangeId++;
    Remember();
    return true;
}

static constexpr u32 WaitCalls = 10; // half a second, the thread sleeps between calls that did nothing

bool Trainer_Update()
{
    static u32 calls_left;
    const bool tries_again = calls_left == 0;
    if (!tries_again)
        calls_left--;
    Cheat work;
    size_t index = 0;
    bool wants_on = false, is_leaving = false;
    u32 generation = 0;
    {
        const Locked locked;
        generation = g_Trainer.View.Generation;
        if (!g_Leaving.empty())
        {
            work = g_Leaving.front();
            g_Leaving.erase(g_Leaving.begin());
            is_leaving = true;
        }
        else
        {
            // those that go off come first, they can use the same code as others
            const size_t count = g_Trainer.Cheats.size();
            const auto needs = [&](bool on)
            {
                for (index = 0; index < count; index++)
                {
                    Cheat& cheat = g_Trainer.Cheats[index];
                    wants_on = IsWanted(index);
                    if (wants_on != on || (cheat.IsWaiting ? !tries_again : !cheat.View.Error.empty()))
                        continue;
                    if (wants_on != cheat.View.IsApplied || (wants_on ? cheat.HasNewValue : cheat.IsPartly))
                        return true;
                }
                return false;
            };
            if (!needs(false) && !needs(true))
                return false;
            work = g_Trainer.Cheats[index];
            g_Trainer.Cheats[index].HasNewValue = false;
        }
    }
    const GameInfo game = Engine_GetInfo();
    std::string error = game.Error != 0 ? GetErrorText(game.Error) : "";
    if (error.empty())
        error = Apply(work, wants_on, game);
    const Locked locked;
    if (is_leaving || generation != g_Trainer.View.Generation || index >= g_Trainer.Cheats.size())
    {
        // another file came meanwhile
        if (!is_leaving && (work.View.IsApplied || work.IsPartly))
            g_Leaving.push_back(work);
        return true;
    }
    Cheat& cheat = g_Trainer.Cheats[index];
    cheat.Actions = work.Actions;
    cheat.View.IsApplied = work.View.IsApplied;
    cheat.IsPartly = work.IsPartly;
    if (!error.empty() && (game.Error == TalError_Timeout || (game.Error == 0 && g_HasTimedOut)))
    {
        // it stays on, and the game gets it when it goes on
        calls_left = WaitCalls;
        cheat.HasNewValue |= wants_on && work.View.IsApplied;
        cheat.IsWaiting = cheat.ChangeId == work.ChangeId;
        cheat.View.Error = cheat.IsWaiting ? "Waiting for the game, it's paused" : "";
        return false;
    }
    cheat.IsWaiting = false;
    cheat.View.Error = error;
    if (!error.empty() && wants_on && !work.View.IsApplied)
        cheat.View.IsOn = false;
    return true;
}
