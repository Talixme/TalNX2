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
void        Server_FilesChanged(); // main.cpp has this. the pc sent or deleted a cheat file
