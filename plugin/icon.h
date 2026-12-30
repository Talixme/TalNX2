// the main color of a game's icon, for the bar of the menu
#pragma once
#include <stddef.h>
#include <stdint.h>

// 0xRRGGBB. white text can be read on it. the same as in the promo images of the pc
uint32_t Icon_GetColor(const uint8_t* jpeg, size_t size); // 0 if it isn't one
uint32_t Icon_FindColor(uint64_t title); // of the icon that nx2-flow keeps on the sd card. 0 if there is none
static constexpr uint32_t Icon_DefaultColor = 0x236BD7;
