// Line icons from Lucide (https://lucide.dev, license in res/licenses.txt), drawn as vector shapes.
#pragma once
#include "util.h"
#include <d2d1_1.h>

enum class Icon { Undo, Shuffle, Names, Folder, Star, Eye, Search, Check, Sort, Picture, Gear, Update, Count };

class IconSet {
public:
    // Centered at x, y. base = transform that is active outside of this call.
    void draw(ID2D1DeviceContext* dc, Icon icon, float x, float y, float size, ID2D1Brush* brush, float stroke = 2, bool fill = false,
              const D2D1::Matrix3x2F& base = D2D1::Matrix3x2F::Identity(), float degrees = 0);
    void reset();   // shapes belong to the graphics device

private:
    ComPtr<ID2D1PathGeometry> shapes_[size_t(Icon::Count)];
    ComPtr<ID2D1StrokeStyle> round_;
};
