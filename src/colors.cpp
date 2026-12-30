#include "colors.h"
#include <algorithm>

namespace {

Hue hueOf(int r, int g, int b, int max, int chroma) {
    float h = max == r ? float(g - b) / chroma : max == g ? 2 + float(b - r) / chroma : 4 + float(r - g) / chroma;
    h *= 60;
    if (h < 0) h += 360;
    if (h < 15 || h >= 345) return HueRed;
    if (h < 45) return HueOrange;
    if (h < 70) return HueYellow;
    if (h < 170) return HueGreen;
    if (h < 255) return HueBlue;
    return h < 290 ? HuePurple : HuePink;
}

} // namespace

PictureColor analyzeColor(const std::vector<uint32_t>& px) {
    struct Sum { double w = 0, r = 0, g = 0, b = 0; } sums[HueGray];
    size_t seen = 0, colored = 0;
    double total = 0;
    for (size_t i = 0; i < px.size(); i += 5) {   // every fifth pixel is plenty
        int r = (px[i] >> 16) & 255, g = (px[i] >> 8) & 255, b = px[i] & 255;
        int max = std::max({r, g, b}), chroma = max - std::min({r, g, b});
        ++seen;
        if (chroma < 30 || chroma * 4 < max) continue;
        ++colored;
        auto& s = sums[hueOf(r, g, b, max, chroma)];
        double w = chroma;   // vivid pixels count more
        s.w += w;
        s.r += w * r;
        s.g += w * g;
        s.b += w * b;
        total += w;
    }
    PictureColor c;
    double share = seen ? double(colored) / double(seen) : 0;
    if (share < 0.10) c.hues = 1 << HueGray;
    else
        for (int i = 0; i < HueGray; ++i)
            if (sums[i].w >= total * 0.22) c.hues |= uint8_t(1 << i);
    if (share >= 0.03) {
        auto& s = *std::max_element(std::begin(sums), std::end(sums), [](auto& a, auto& b) { return a.w < b.w; });
        c.accent = uint32_t(s.r / s.w) << 16 | uint32_t(s.g / s.w) << 8 | uint32_t(s.b / s.w);
    }
    return c;
}
