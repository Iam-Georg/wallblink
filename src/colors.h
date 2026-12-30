// Finds the colors that stand out in a picture.
#pragma once
#include "util.h"

enum Hue { HueRed, HueOrange, HueYellow, HueGreen, HueBlue, HuePurple, HuePink, HueGray, HueCount };

struct PictureColor {
    uint8_t hues = 0;      // one bit per Hue
    uint32_t accent = 0;   // 0xRRGGBB, average of the strongest color; 0 = practically colorless
};

PictureColor analyzeColor(const std::vector<uint32_t>& bgra);
