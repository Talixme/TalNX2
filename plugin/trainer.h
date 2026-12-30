// the cheats of a .tnx file: switches, values and what they do. the menu and the pc use the same ones
#pragma once
#include "tal_link.h"
#include <string>
#include <vector>

struct ValueName
{
    u64         Bits;
    std::string Name;
};

struct CheatValue
{
    std::string Name;
    u32         Type;
    u64         Bits;
    double      Min, Max; // no limits if both are the same
    u64         Default = 0;
    std::vector<ValueName> Names; // to choose from. empty for any number
};

struct CheatView
{
    std::string Name, Group, Note, Error;
    int         Parent; // -1 for none
    bool        IsOn, IsApplied;
    bool        ChangesSave = false; // for good. its note says so in the file
    std::vector<CheatValue> Values;
};

struct TrainerView
{
    std::string Title, Author, BuildId, Error;
    std::string Version; // of the game, for people. can be empty
    std::string From; // the build that the cheats were made for, if it isn't BuildId. then only those are here that can work
    u32         Hidden = 0; // the others
    u32         Generation = 0; // changes with each file
    u32         LastCount = 0; // of cheats that were on the last time, and can be turned on again
    std::vector<CheatView> Cheats;
};

TrainerView Trainer_Get();
// empty if it's right, or says what is wrong with it. what was on in the same game before turns on again, and values stay
std::string Trainer_Load(const std::string& text);
void        Trainer_Unload();
// how many cheats of a file can work in another version of the game: they find their place with a pattern, and use no
// other addresses. 0 if there is something wrong with it
u32         Trainer_CountPortable(const std::string& text, u32* all);
bool        Trainer_SetOn(u32 cheat, bool on);
bool        Trainer_SetValue(u32 cheat, u32 value, u64 bits);
// what the user turned on and which values are not the file's, as text for the sd card. the build is that of the game
void        Trainer_SetLast(const std::string& build, const std::string& text);
// true if it's something new since the last call
bool        Trainer_TakeLast(std::string* build, std::string* text);
void        Trainer_TurnOnLast(); // not those that change the save
// turns cheats on and off in the game. call it all the time from one thread. true if there is more to do
bool        Trainer_Update();
// they changed since then, or the game did
void        Trainer_Forget();

std::string FormatValue(u32 type, u64 bits);
double      ToDouble(u32 type, u64 bits);
u64         FromDouble(u32 type, double value);
