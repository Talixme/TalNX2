// the cheat files on the sd card, and what the pc can do with files
#pragma once
#include <string>
#include <switch.h>
#include <vector>

extern const char CheatFolder[]; // /talnx2/trainers

struct CheatFile
{
    std::string Name; // in the folder
    std::string Title;
};

// those for this version of the game. others counts the rest
std::vector<CheatFile> Files_FindCheats(const std::string& build, int* others);
bool        Files_Read(const std::string& path, std::string* out);
// these return what is wrong, or nothing. paths are from the root of the sd card
std::string Files_List(const std::string& path, std::string* json);
std::string Files_ReadPart(const std::string& path, u64 offset, void* out, u32 max_size, u32* size, u64* total);
// at 0 it starts a new file. the file is only replaced once the last part is there.
std::string Files_WritePart(const std::string& path, u64 offset, const void* data, u32 size, bool is_last);
std::string Files_Delete(const std::string& path);
