// cheats from github: finds the file for the version of the game that is open, and puts it on the sd card
#pragma once
#include <string>
#include <switch.h>

enum class OnlineState
{
    None,    // didn't look yet
    Busy,
    Missing, // github has none for this version
    Changed, // it's another one than on the sd card. Online_Start with updates gets it
    Same,
    Failed,
};

struct OnlineView
{
    OnlineState State = OnlineState::None;
    std::string Build, File; // what it looked for, and the name on github
    std::string Error;       // for Failed
};

// looks in another thread, and gets the file if there is none on the card yet. if updates, it also takes the place of the
// one that is there. false if it's still busy
bool        Online_Start(const std::string& build, bool updates);
OnlineView  Online_Get();
// the file that is new on the card since the last call
bool        Online_TakeFile(std::string* name);
// forgets what it found. what still runs ends soon
void        Online_Reset();
// if it looks by itself
bool        Online_IsAutomatic();
void        Online_SetAutomatic(bool is_on);
// for tests: the names and hashes in github's list of a folder
size_t      Online_CountFiles(const std::string& json);
std::string Online_GetHash(const std::string& data);
