// the cheat files on the sd card, and what the pc can do with files
#pragma once
#include <string>
#include <switch.h>
#include <vector>

extern const char CheatFolder[]; // /talnx2/cheats

struct CheatFile
{
    std::string Name; // in the folder
    std::string Title;
};

// cheat files are called title_build.tnx, so the right one is found without opening them
std::string Files_GetName(const std::string& title, const std::string& build);
// 16 digits, or empty if the name has none
std::string Files_GetBuild(const std::string& name);
// gives files with another name theirs, and moves those from /talnx2/trainers, where they were until 1.7. there is only
// one for each version of a game: the newest. the others get .bak at the end
void        Files_Tidy();
// those for this version of the game. others counts the rest
std::vector<CheatFile> Files_FindCheats(const std::string& build, int* others);
// puts this in the place of the one for the same version. name is what it's called then. what is wrong, or nothing
std::string Files_SaveCheats(const std::string& text, std::string* name);
bool        Files_Read(const std::string& path, std::string* out);
// a line like build=, from the start of a cheat file
std::string Files_GetField(const std::string& text, const std::string& name);
// replaces it once all of it is there. the old one can stay with .bak at the end. what is wrong, or nothing
std::string Files_Save(const std::string& path, const std::string& text, bool keeps_old);
// these return what is wrong, or nothing. paths are from the root of the sd card
std::string Files_List(const std::string& path, std::string* json);
std::string Files_ReadPart(const std::string& path, u64 offset, void* out, u32 max_size, u32* size, u64* total);
// at 0 it starts a new file. the file is only replaced once the last part is there.
std::string Files_WritePart(const std::string& path, u64 offset, const void* data, u32 size, bool is_last);
std::string Files_Delete(const std::string& path);

extern const char OverlayPath[];
// the overlay is only for that
bool Files_HasUltrahand();
