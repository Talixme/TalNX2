// how ultrahand's overlay gets the plugin's menu. src/plugin/plugin.cpp has the other side, see nx2-imgui.patch
#pragma once
#include <switch.h>

enum : u32
{
    GuestCommand_Show = 0x54414C, // a version of the link, and a session. the plugin uses it like the one of nx2-imgui
};

static constexpr Result GuestResult_Busy = MAKERESULT(Module_Libnx, LibnxError_AlreadyInitialized); // nx2-imgui shows it
