// there is no session from hen in an overlay. plugins.cpp only needs these to link
#include "../plugin/control.h"
Result Control_Start(Handle, Result (*)(Handle*)) { return 0; }
void   Control_Stop() {}
bool   Control_IsExitRequested() { return false; }
