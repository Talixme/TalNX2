// the cheats of a .tnx file: switches, values and what they do. the menu and the pc use the same ones
#pragma once
#include "tal_link.h"
#include <string>
#include <vector>

struct CheatValue
{
    std::string Name;
    u32         Type;
    u64         Bits;
    double      Min, Max; // no limits if both are the same
};

struct CheatView
{
    std::string Name, Group, Note, Error;
    int         Parent; // -1 for none
    bool        IsOn, IsApplied;
    std::vector<CheatValue> Values;
};

struct TrainerView
{
    std::string Title, Author, BuildId, Error;
    std::string Version; // of the game, for people. can be empty
    u32         Generation = 0; // changes with each file
    std::vector<CheatView> Cheats;
};

TrainerView Trainer_Get();
// empty if it's right, or says what is wrong with it
std::string Trainer_Load(const std::string& text);
void        Trainer_Unload();
bool        Trainer_SetOn(u32 cheat, bool on);
bool        Trainer_SetValue(u32 cheat, u32 value, u64 bits);
// turns cheats on and off in the game. call it all the time from one thread. true if there is more to do
bool        Trainer_Update();
// they changed since then, or the game did
void        Trainer_Forget();

std::string FormatValue(u32 type, u64 bits);
double      ToDouble(u32 type, u64 bits);
u64         FromDouble(u32 type, double value);
