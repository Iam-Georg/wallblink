// Colors of the window. They follow the taskbar, see loadTheme() in picker.cpp.
#pragma once
#include "util.h"
#include <d2d1_1.h>

extern uint32_t cBg, cTile, cSel, cText, cDim, cWarn;
extern bool cDark;

inline D2D1_COLOR_F rgb(uint32_t c, float a = 1) {
    return {((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, a};
}
