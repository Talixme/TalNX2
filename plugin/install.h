// puts the module on the sd card, where kaihen loads it into one game
#pragma once
#include <string>
#include <switch.h>

extern const u8 HelperData[];
extern const size_t HelperSize;
extern const u8 FlowHelperData[]; // the same for nx2-flow's game loader, without the title and version of a game
extern const size_t FlowHelperSize;
extern const char AppVersion[];
extern const char StartingText[]; // from the next one, while the game still loads

// nx2-flow can start a game with LayeredFS in the place of another title, and then the console only knows that one. this is the
// real one, and its name if nx2-flow has it. loads files the first time for each start of a game
u64  Install_FindTitle(const struct GameInfo& game, std::string* name);
bool Install_IsAdded(u64 program_id);
std::string Install_StartInFlow(u64* title); // into the game that runs right now, without a restart. the next functions need one
std::string Install_AddToFlow(u64* title); // the game that nx2-flow's game loader runs right now
std::string Install_Add(u64 program_id); // empty if it worked. the game has it after its next start
// the module in all games that nx2-flow starts for the console's own loader, so that it's there before their first start. and
// newer files where it already is. returns how many files are new
int  Install_Prepare();
bool Install_IsAutomatic(); // whether games that don't have it get it from that
void Install_SetAutomatic(bool is_on);
int  Install_RemoveAll(); // from how many games, or -1
