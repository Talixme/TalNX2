// cheats from github: finds the file for the version of the game that is open, and puts it on the sd card.
// and new versions of this plugin
#pragma once
#include <string>
#include <switch.h>
#include <vector>

enum class OnlineState
{
    None,    // didn't look yet
    Busy,
    Missing, // github has none for this version
    Changed, // it's another one than on the sd card. Online_Start with updates gets it
    Same,
    Failed,
};

// cheats for another version of the same game
struct OtherCheats
{
    std::string File, Title, Version, Build; // the version can be empty
    u32         Count, All; // how many of all can work
};

struct OnlineView
{
    OnlineState State = OnlineState::None;
    std::string Build, File; // what it looked for, and the name on github
    std::string Error;       // for Failed
    std::vector<OtherCheats> Others; // for Missing, if there is no file on the card either
};

// looks in another thread, and gets the file if there is none on the card yet. if updates, it also takes the place of the
// one that is there. false if it's still busy
// title and name of the game are for cheats of other versions. other is the name on github of such a file, and gets it
bool        Online_Start(const std::string& build, bool updates, u64 title = 0, const std::string& name = "", const std::string& other = "");
OnlineView  Online_Get();
// the file that is new on the card since the last call
bool        Online_TakeFile(std::string* name);
// forgets what it found. what still runs ends soon
void        Online_Reset();

enum class UpdateState
{
    None, // didn't look yet
    Unknown, // couldn't look, Error says why
    Same, // there is no newer one
    Newer,
    Busy, // installs it
    Restarts,
    Failed,
};

struct UpdateView
{
    UpdateState State = UpdateState::None;
    std::string Version, Error; // the newest one, and what went wrong
};

// looks for the newest release in the same thread as the cheats, or installs it and starts the plugin again. false if
// that thread is still busy
bool        Online_StartUpdate(bool installs);
UpdateView  Online_GetUpdate();
// for tests: if a version like 1.10.0 is newer than another
bool        Online_IsNewer(const std::string& version, const std::string& than);
// if it looks by itself
bool        Online_IsAutomatic();
void        Online_SetAutomatic(bool is_on);
// for tests: the names and hashes in github's list of a folder
size_t      Online_CountFiles(const std::string& json);
std::string Online_GetHash(const std::string& data);
