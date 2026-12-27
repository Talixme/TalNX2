#pragma once
#include <string>
#include <switch.h>

static constexpr int ServerPort = 7332;
struct ServerState
{
    std::string Address, Client, Error; // empty for none
};
Result      Server_Start(); // starts the thread, call it once
ServerState Server_GetState();
// starts the file on the sd card. the game stays open, and cheats turn off. only returns if it failed
void        Server_RestartPlugin();
void        Server_FilesChanged(); // main.cpp has this. the pc sent or deleted a cheat file
