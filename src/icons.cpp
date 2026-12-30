#include "icons.h"
#include <cstdlib>
#include <cstring>

namespace {

// Path data of Lucide 1.96.0 on a 24 x 24 grid; circles are written as two arcs.
const char* const kPaths[] = {
    // undo-2
    "M9 14 4 9l5-5M4 9h10.5a5.5 5.5 0 0 1 5.5 5.5 5.5 5.5 0 0 1-5.5 5.5H11",
    // shuffle
    "m18 14 4 4-4 4M18 2l4 4-4 4M2 18h1.973a4 4 0 0 0 3.3-1.7l5.454-8.6a4 4 0 0 1 3.3-1.7H22M2 6h1.972a4 4 0 0 1 3.6 2.2"
    "M22 18h-6.041a4 4 0 0 1-3.3-1.8l-.359-.45",
    // type
    "M12 4v16M4 7V5a1 1 0 0 1 1-1h14a1 1 0 0 1 1 1v2M9 20h6",
    // folder
    "M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13a2 2 0 0 0 2 2Z",
    // star
    "M11.525 2.295a.53.53 0 0 1 .95 0l2.31 4.679a2.12 2.12 0 0 0 1.595 1.16l5.166.756a.53.53 0 0 1 .294.904l-3.736 3.638"
    "a2.12 2.12 0 0 0-.611 1.878l.882 5.14a.53.53 0 0 1-.771.56l-4.618-2.428a2.12 2.12 0 0 0-1.973 0L6.396 21.01"
    "a.53.53 0 0 1-.77-.56l.881-5.139a2.12 2.12 0 0 0-.611-1.879L2.16 9.795a.53.53 0 0 1 .294-.906l5.165-.755"
    "a2.12 2.12 0 0 0 1.597-1.16z",
    // eye
    "M2.062 12.348a1 1 0 0 1 0-.696 10.75 10.75 0 0 1 19.876 0 1 1 0 0 1 0 .696 10.75 10.75 0 0 1-19.876 0"
    "M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0",
    // search
    "m21 21-4.34-4.34M3 11a8 8 0 1 0 16 0a8 8 0 1 0-16 0",
    // check
    "M20 6 9 17l-5-5",
    // arrow-down-up
    "m3 16 4 4 4-4M7 20V4M21 8l-4-4-4 4M17 4v16",
    // image
    "M5 3h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2zM7 9a2 2 0 1 0 4 0a2 2 0 1 0-4 0"
    "M21 15l-3.086-3.086a2 2 0 0 0-2.828 0L6 21",
    // settings
    "M9.671 4.136a2.34 2.34 0 0 1 4.659 0 2.34 2.34 0 0 0 3.319 1.915 2.34 2.34 0 0 1 2.33 4.033 2.34 2.34 0 0 0 0 3.831"
    " 2.34 2.34 0 0 1-2.33 4.033 2.34 2.34 0 0 0-3.319 1.915 2.34 2.34 0 0 1-4.659 0 2.34 2.34 0 0 0-3.32-1.915"
    " 2.34 2.34 0 0 1-2.33-4.033 2.34 2.34 0 0 0 0-3.831A2.34 2.34 0 0 1 6.35 6.051a2.34 2.34 0 0 0 3.319-1.915"
    "M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0",
    // refresh-cw
    "M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8M21 3v5h-5M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16M8 16H3v5",
};
static_assert(std::size(kPaths) == size_t(Icon::Count));

// Reads the SVG path commands that occur above: M L H V A Z, absolute and relative.
void parse(const char* p, ID2D1GeometrySink* s) {
    D2D1_POINT_2F at{}, start{};
    bool open = false;
    char cmd = 0;
    auto num = [&] {
        while (*p == ' ' || *p == ',') ++p;
        char* e = nullptr;
        float v = std::strtof(p, &e);
        p = e;
        return v;
    };
    auto end = [&](D2D1_FIGURE_END how) {
        if (open) s->EndFigure(how);
        open = false;
    };
    for (;;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        if (std::strchr("MmLlHhVvAaZz", *p)) cmd = *p++;
        bool rel = cmd >= 'a';
        D2D1_POINT_2F o = rel ? at : D2D1_POINT_2F{};
        switch (rel ? cmd - 32 : cmd) {
            case 'M':
                end(D2D1_FIGURE_END_OPEN);
                at.x = o.x + num();
                at.y = o.y + num();
                start = at;
                s->BeginFigure(at, D2D1_FIGURE_BEGIN_FILLED);
                open = true;
                cmd = rel ? 'l' : 'L';   // further pairs are lines
                break;
            case 'L': at.x = o.x + num(); at.y = o.y + num(); s->AddLine(at); break;
            case 'H': at.x = o.x + num(); s->AddLine(at); break;
            case 'V': at.y = o.y + num(); s->AddLine(at); break;
            case 'A': {
                float rx = num(), ry = num(), angle = num();
                bool large = num() != 0, sweep = num() != 0;
                at.x = o.x + num();
                at.y = o.y + num();
                s->AddArc({at, {rx, ry}, angle, sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                           large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
                break;
            }
            case 'Z': end(D2D1_FIGURE_END_CLOSED); at = start; break;
            default: return;
        }
    }
    end(D2D1_FIGURE_END_OPEN);
}

} // namespace

void IconSet::draw(ID2D1DeviceContext* dc, Icon icon, float x, float y, float size, ID2D1Brush* brush, float stroke, bool fill,
                   const D2D1::Matrix3x2F& base, float degrees) {
    auto& g = shapes_[size_t(icon)];
    if (!g) {
        ComPtr<ID2D1Factory> f;
        ComPtr<ID2D1GeometrySink> s;
        dc->GetFactory(&f);
        if (!round_)
            f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                                 nullptr, 0, &round_);
        if (FAILED(f->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) { g.Reset(); return; }
        parse(kPaths[size_t(icon)], s.Get());
        if (FAILED(s->Close())) { g.Reset(); return; }
    }
    float k = size / 24;
    dc->SetTransform(D2D1::Matrix3x2F::Translation(-12, -12) * D2D1::Matrix3x2F::Rotation(degrees) * D2D1::Matrix3x2F::Scale(k, k) *
                     D2D1::Matrix3x2F::Translation(x, y) * base);
    if (fill) dc->FillGeometry(g.Get(), brush);
    dc->DrawGeometry(g.Get(), brush, stroke, round_.Get());
    dc->SetTransform(base);
}

void IconSet::reset() {
    for (auto& s : shapes_) s.Reset();
    round_.Reset();
}
