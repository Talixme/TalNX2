// what the pc can do with the console itself: pictures of the screen, and a controller
#pragma once
#include <string>
#include <switch.h>

struct PadInput
{
    u64 Buttons;     // HidNpadButton, with home in bit 18 and capture in bit 19
    s32 LeftX, LeftY, RightX, RightY; // up to 0x7FFF
    u32 HoldMs;
};

// a jpeg. empty if it worked. offset 0 takes a new one, and the others get what didn't fit. it's gone from the album after the last part
std::string Remote_TakeScreenshot(u64 offset, void* out, u32 max_size, u32* size, u64* total);
// presses this and lets go after the time. it's a controller of its own, that stays connected until Remote_RemovePad
std::string Remote_Press(const PadInput& input);
std::string Remote_RemovePad(u64 handle = 0); // 0 is the own one
// all controllers, for people to read. adds the one of this too
std::string Remote_ListPads(std::string* out);
// what the home menu calls a title
std::string Remote_GetName(u64 title, std::string* name);
// also when the game hangs and the HOME button does nothing. what it hasn't saved is lost
std::string Remote_CloseGame(u64 pid);
// everything that runs on the console, as pairs of process and title. to see what died
u32         Remote_ListProcesses(u64* out, u32 most);
