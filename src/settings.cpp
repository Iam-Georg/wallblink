// Picker, second part: the settings page, and changing the wallpaper automatically.
#include "picker.h"
#include "theme.h"
#include <algorithm>
#include <cmath>

namespace {

enum Row { RowChange, RowFrom, RowDay, RowNight, RowStart, RowHotkey, RowLight, RowMotion, RowRenderer, RowUpdates };
constexpr int kTimeStep = 30, kDayMinutes = 24 * 60;
constexpr DWORD kRetryMs = 60'000, kLongestWaitMs = 3'600'000;

// The config file always uses the English names.
std::wstring hotkeyLabel(std::wstring s) {
    auto swap = [&](const wchar_t* en, const wchar_t* de) {
        if (size_t p = s.find(en); p != s.npos) s.replace(p, wcslen(en), tr(en, de));
    };
    swap(L"Ctrl", L"Strg");
    swap(L"Shift", L"Umschalt");
    swap(L"Space", L"Leertaste");
    return s;
}

std::wstring stem(const std::wstring& path) {
    std::wstring n = path.substr(path.find_last_of(L'\\') + 1);
    return n.substr(0, n.rfind(L'.'));
}

std::wstring dateText(SYSTEMTIME t, int daysBack) {
    if (daysBack) {
        FILETIME f;
        SystemTimeToFileTime(&t, &f);
        ULARGE_INTEGER u{{f.dwLowDateTime, f.dwHighDateTime}};
        u.QuadPart -= uint64_t(daysBack) * 864'000'000'000ull;
        f = {u.LowPart, u.HighPart};
        FileTimeToSystemTime(&f, &t);
    }
    wchar_t b[32];
    swprintf(b, 32, L"%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
    return b;
}

} // namespace

void Picker::setConfig(const Config& c) {
    bool first = !configured_;
    bool changed = c.change != cfg_.change || c.dayPicture != cfg_.dayPicture || c.nightPicture != cfg_.nightPicture ||
                   c.dayStart != cfg_.dayStart || c.nightStart != cfg_.nightStart;
    configured_ = true;
    cfg_ = c;
    setNames(c.names);
    setSort(c.sort);
    setColumns(c.columns);
    if (colorLight_ != c.colorLight) { colorLight_ = c.colorLight; invalidate(); }
    if (first) startPending_ = c.change == Change::Start;   // done as soon as the pictures are known
    else if (changed) autoEdited();
    rebuildSettings();
}

// ---------------------------------------------------------------- Automatic change

// Name of the period we are in. The wallpaper is changed once per period; what the user picks stays until the next one.
std::wstring Picker::autoPeriod(int* minutesLeft) const {
    SYSTEMTIME now;
    GetLocalTime(&now);
    int m = now.wHour * 60 + now.wMinute;
    if (cfg_.change != Change::DayNight) {
        *minutesLeft = kDayMinutes - m;
        return dateText(now, 0);
    }
    int d = cfg_.dayStart, n = cfg_.nightStart;
    bool day = d < n ? m >= d && m < n : m >= d || m < n;
    int from = day ? d : n, to = day ? n : d;
    *minutesLeft = (to - m + kDayMinutes) % kDayMinutes;
    return dateText(now, m < from ? 1 : 0) + (day ? L" day" : L" night");   // may have begun yesterday
}

void Picker::autoDone() {
    int left;
    std::wstring now = cfg_.change == Change::Daily || cfg_.change == Change::DayNight ? autoPeriod(&left) : L"";
    startPending_ = false;
    if (now == autoDone_) return;
    autoDone_ = now;
    if (onSave) onSave(dataDir + L"\\auto.txt", {now});
}

// The user switched it on or changed something about it.
void Picker::autoEdited() {
    if (cfg_.change == Change::DayNight) autoDone_.clear();   // show the right picture now
    else autoDone();                                          // the next change is tomorrow or at the next start
    autoCheck();
}

// Changes the wallpaper if it is due and sets the timer for the next time.
void Picker::autoCheck() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kAutoTimer);
    if (cfg_.change == Change::Off || (cfg_.change == Change::Start && !startPending_)) return;
    if (visible_ && !settings_) return;                                      // asked again when the window closes
    if (cfg_.change != Change::DayNight && items_.empty()) return;           // asked again when there are pictures
    int left = 0;
    std::wstring period = autoPeriod(&left);
    if (cfg_.change == Change::Start || period != autoDone_) {
        if (fullScreenAppRunning()) {   // never disturb a game
            logf("automatic change waits for a full-screen app");
            SetTimer(hwnd_, kAutoTimer, kRetryMs, nullptr);
            return;
        }
        std::wstring path;
        uint64_t key = 0;
        if (cfg_.change == Change::DayNight) {
            path = period.ends_with(L"day") ? cfg_.dayPicture : cfg_.nightPicture;
            for (auto& it : items_)
                if (!_wcsicmp(it->f.path.c_str(), path.c_str())) key = it->f.key;
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) path.clear();
        } else {
            std::vector<const Item*> ok, favs;
            for (auto& it : items_)
                if (it->state != State::Broken && it->f.key != current_) {
                    ok.push_back(it.get());
                    if (it->fav) favs.push_back(it.get());
                }
            if (cfg_.favoritesOnly && !favs.empty()) ok = favs;
            if (!ok.empty()) {
                const Item* it = ok[randomIndex(ok.size())];
                path = it->f.path;
                key = it->f.key;
            }
        }
        logf("automatic change: %ls (%ls)", path.c_str(), period.c_str());
        if (!path.empty() && (!key || key != current_)) {
            path = remember(path, key);
            if (!settings_) selectCurrent();
            if (onPick) onPick(path);
            invalidate();
        }
        autoDone();
    }
    if (cfg_.change == Change::Start) return;
    // Look at the clock at least once an hour, in case it was changed or the PC was asleep.
    SYSTEMTIME now;
    GetLocalTime(&now);
    DWORD ms = DWORD(std::max(left, 1)) * 60'000 - now.wSecond * 1000 + 500;
    SetTimer(hwnd_, kAutoTimer, std::min(ms, kLongestWaitMs), nullptr);
}

// ---------------------------------------------------------------- Settings page

void Picker::openSettings(bool open) {
    if (open == settings_) return;
    endPreview();
    settings_ = open;
    capturing_ = false;
    chooseFor_ = 0;
    note_.clear();
    typing_ = false;
    hover_ = -1;
    part_ = NoPart;
    hot_ = NoBtn;
    focusRow_ = -1;
    settingsA_ = 0;
    openMs_ = 0;
    if (open) autostart_ = autostartEnabled();
    rebuildSettings();
    relayout();   // the page may need a taller window
    invalidate();
}

void Picker::rebuildSettings() {
    cells_.clear();
    rows_.clear();
    if (!settings_) return;
    auto row = [&](const wchar_t* label) { rows_.push_back(label); };
    auto cell = [&](int id, int value, std::wstring text, bool on, CellKind kind = Option) {
        cells_.push_back({id, value, int(rows_.size()) - 1, on, kind, std::move(text), nullptr, 0, {}});
    };
    const Config& c = cfg_;
    row(tr(L"Change automatically", L"Automatisch wechseln"));
    cell(RowChange, int(Change::Off), tr(L"Off", L"Aus"), c.change == Change::Off);
    cell(RowChange, int(Change::Start), tr(L"Every start", L"Bei jedem Start"), c.change == Change::Start);
    cell(RowChange, int(Change::Daily), tr(L"Daily", L"Täglich"), c.change == Change::Daily);
    cell(RowChange, int(Change::DayNight), tr(L"Day and night", L"Tag und Nacht"), c.change == Change::DayNight);
    if (c.change == Change::Start || c.change == Change::Daily) {
        row(tr(L"Pictures to choose from", L"Auswahl aus"));
        cell(RowFrom, 0, tr(L"All", L"Allen"), !c.favoritesOnly);
        cell(RowFrom, 1, tr(L"Favorites", L"Favoriten"), c.favoritesOnly);
    }
    if (c.change == Change::DayNight) {
        for (int id : {RowDay, RowNight}) {
            const std::wstring& pic = id == RowDay ? c.dayPicture : c.nightPicture;
            row(id == RowDay ? tr(L"Day", L"Tag") : tr(L"Night", L"Nacht"));
            cell(id, 0, pic.empty() ? tr(L"Choose a picture\x2026", L"Bild wählen\x2026") : stem(pic), false, Button);
            cell(id, 1, tr(L"from ", L"ab ") + timeText(id == RowDay ? c.dayStart : c.nightStart), false, Fixed);
            cell(id, 2, L"\x2212", false, Button);
            cell(id, 3, L"+", false, Button);
        }
    }
    row(tr(L"Start with Windows", L"Mit Windows starten"));
    cell(RowStart, 0, tr(L"Off", L"Aus"), !autostart_);
    cell(RowStart, 1, tr(L"On", L"An"), autostart_);
    if (canUpdate) {
        row(tr(L"Look for updates", L"Nach Updates suchen"));
        cell(RowUpdates, 0, tr(L"Off", L"Aus"), !c.updates);
        cell(RowUpdates, 1, tr(L"On", L"An"), c.updates);
    }
    row(tr(L"Hotkey", L"Tastenkürzel"));
    cell(RowHotkey, 0, capturing_ ? tr(L"Press the new keys\x2026", L"Neue Tasten drücken\x2026") : hotkeyLabel(c.hotkeyText), capturing_, Button);
    row(tr(L"Light around the mouse", L"Licht um die Maus"));
    cell(RowLight, 0, tr(L"White", L"Weiß"), !c.colorLight);
    cell(RowLight, 1, tr(L"Color of the picture", L"Farbe des Bildes"), c.colorLight);
    row(tr(L"Animations", L"Animationen"));
    cell(RowMotion, int(Motion::System), tr(L"As in Windows", L"Wie in Windows"), c.motion == Motion::System);
    cell(RowMotion, int(Motion::On), tr(L"On", L"An"), c.motion == Motion::On);
    cell(RowMotion, int(Motion::Off), tr(L"Off", L"Aus"), c.motion == Motion::Off);
    row(tr(L"Drawing", L"Darstellung"));
    cell(RowRenderer, 0, tr(L"Save memory", L"Speicher sparen"), !c.gpu);
    cell(RowRenderer, 1, tr(L"Graphics card", L"Grafikkarte"), c.gpu);
    invalidate();
}

void Picker::activate(int id, int value) {
    Config& c = cfg_;
    auto save = [&](const wchar_t* key, const std::wstring& v) { if (onSetting) onSetting(key, v); };
    note_.clear();
    if (id != RowHotkey) capturing_ = false;
    switch (id) {
        case RowChange:
            if (c.change == Change(value)) break;
            c.change = Change(value);
            save(L"change", changeName(c.change));
            if (c.change == Change::DayNight && (c.dayPicture.empty() || c.nightPicture.empty())) {
                chooseDayNight(c.dayPicture.empty() ? 1 : 2);
                return;
            }
            autoEdited();
            break;
        case RowFrom:
            c.favoritesOnly = value == 1;
            save(L"change_from", value ? L"favorites" : L"all");
            break;
        case RowDay:
        case RowNight: {
            if (value == 0) { chooseDayNight(id == RowDay ? 1 : 2); return; }
            int& t = id == RowDay ? c.dayStart : c.nightStart;
            int step = value == 2 ? -kTimeStep : kTimeStep;
            do t = (t + step + kDayMinutes) % kDayMinutes; while (c.dayStart == c.nightStart);
            save(id == RowDay ? L"day_start" : L"night_start", timeText(t));
            autoEdited();
            break;
        }
        case RowStart:
            autostart_ = value == 1;
            if (onAutostart) onAutostart(autostart_);
            break;
        case RowUpdates:
            c.updates = value == 1;
            save(L"updates", value ? L"on" : L"off");
            break;
        case RowHotkey: capturing_ = !capturing_; break;
        case RowLight:
            c.colorLight = colorLight_ = value == 1;
            save(L"light", value ? L"color" : L"white");
            break;
        case RowMotion:
            c.motion = Motion(value);
            animate_ = motionActive(c.motion);
            save(L"animations", c.motion == Motion::On ? L"on" : c.motion == Motion::Off ? L"off" : L"system");
            break;
        case RowRenderer:
            c.gpu = value == 1;
            save(L"renderer", value ? L"gpu" : L"software");
            break;
    }
    rebuildSettings();
}

// Back to the pictures; the next one picked is not set as wallpaper but used for the day (1) or the night (2).
void Picker::chooseDayNight(int which) {
    openSettings(false);
    chooseFor_ = which;
    invalidate();
}

void Picker::chosen(const std::wstring& path) {
    bool day = chooseFor_ == 1;
    (day ? cfg_.dayPicture : cfg_.nightPicture) = path;
    if (onSetting) onSetting(day ? L"day_picture" : L"night_picture", path);
    if (day && cfg_.nightPicture.empty()) {
        chooseFor_ = 2;
        openMs_ = 0;
        invalidate();
        return;
    }
    openSettings(true);
    autoEdited();
}

// Takes the next key combination as hotkey. Only looks at keys this window receives anyway.
void Picker::captureHotkey(WPARAM vk) {
    if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) return;
    eatChar_ = true;   // the character belonging to this key is not a search
    auto down = [](int k) { return GetKeyState(k) < 0; };
    bool win = down(VK_LWIN) || down(VK_RWIN);
    std::wstring key;
    if (vk == VK_ESCAPE) {
        capturing_ = false;
        note_.clear();
        rebuildSettings();
        return;
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) key = wchar_t(vk);
    else if (vk >= VK_F1 && vk <= VK_F24) key = L"F" + std::to_wstring(vk - VK_F1 + 1);
    else if (vk == VK_SPACE) key = L"Space";
    bool fkey = vk >= VK_F1 && vk <= VK_F24;
    if (key.empty() || !(down(VK_CONTROL) || down(VK_MENU) || win || fkey)) {
        note_ = tr(L"Use Ctrl, Alt or Win together with a letter, digit or Space, or an F key.",
                   L"Nimm Strg, Alt oder Win zusammen mit Buchstabe, Ziffer oder Leertaste, oder eine F-Taste.");
        invalidate();
        return;
    }
    std::wstring text = std::wstring(down(VK_CONTROL) ? L"Ctrl+" : L"") + (down(VK_MENU) ? L"Alt+" : L"") + (down(VK_SHIFT) ? L"Shift+" : L"") +
                        (win ? L"Win+" : L"") + key;
    UINT mods = (down(VK_CONTROL) ? MOD_CONTROL : 0u) | (down(VK_MENU) ? MOD_ALT : 0u) | (down(VK_SHIFT) ? MOD_SHIFT : 0u) | (win ? MOD_WIN : 0u);
    if (!RegisterHotKey(hwnd_, 2, mods | MOD_NOREPEAT, UINT(vk))) {
        note_ = hotkeyLabel(text) + tr(L" is already used by Windows or another program.", L" wird schon von Windows oder einem anderen Programm benutzt.");
        invalidate();
        return;
    }
    UnregisterHotKey(hwnd_, 2);
    capturing_ = false;
    note_.clear();
    cfg_.hotkeyText = text;
    if (onSetting) onSetting(L"hotkey", text);
    rebuildSettings();
}

void Picker::settingsKey(WPARAM vk) {
    auto usable = [&](size_t i) { return cells_[i].kind != Fixed; };
    int at = -1, row = -1;
    for (size_t i = 0; i < cells_.size(); ++i)
        if (cells_[i].id == focusRow_ && cells_[i].value == focusValue_) { at = int(i); row = cells_[i].row; }
    auto focus = [&](size_t i) { focusRow_ = cells_[i].id; focusValue_ = cells_[i].value; invalidate(); };
    if (vk == VK_ESCAPE) { openSettings(false); return; }
    if (vk == VK_UP || vk == VK_DOWN || vk == VK_TAB) {
        int n = int(rows_.size()), step = vk == VK_UP || (vk == VK_TAB && GetKeyState(VK_SHIFT) < 0) ? -1 : 1;
        row = row < 0 ? (step > 0 ? 0 : n - 1) : (row + step + n) % n;
        int found = -1;
        for (size_t i = 0; i < cells_.size(); ++i)
            if (cells_[i].row == row && usable(i) && (found < 0 || cells_[i].on)) found = int(i);
        if (found >= 0) focus(size_t(found));
    } else if ((vk == VK_LEFT || vk == VK_RIGHT) && at >= 0) {
        int step = vk == VK_LEFT ? -1 : 1, i = at + step;
        while (i >= 0 && i < int(cells_.size()) && cells_[size_t(i)].row == row && !usable(size_t(i))) i += step;
        if (i >= 0 && i < int(cells_.size()) && cells_[size_t(i)].row == row) focus(size_t(i));
    } else if ((vk == VK_RETURN || vk == VK_SPACE) && at >= 0) {
        activate(cells_[size_t(at)].id, cells_[size_t(at)].value);
    }
}

void Picker::drawSettings(ID2D1DeviceContext* dc) {
    const auto& l = lay_;
    const float s = l.s, pitch = 40 * s, ch = 30 * s, left = float(l.pad), a = 0.3f + 0.7f * settingsA_;
    auto color = [&](uint32_t c, float o = 1) { brush_->SetColor(rgb(c, o * a)); return brush_.Get(); };
    auto line = [&](const std::wstring& t, float w, float h, ComPtr<IDWriteTextLayout>& out) {
        if (SUCCEEDED(dw_->CreateTextLayout(t.c_str(), UINT32(t.size()), fInfo_.Get(), w, h, &out))) out->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        return out != nullptr;
    };
    ComPtr<IDWriteTextLayout> t;
    if (line(tr(L"Settings", L"Einstellungen"), 300 * s, 28 * s, t)) dc->DrawTextLayout({left, float(l.searchH)}, t.Get(), color(cDim));

    const float top = l.headH + 4 * s, slide = 6 * s * (1 - settingsA_);
    for (size_t r = 0; r < rows_.size(); ++r) {
        ComPtr<IDWriteTextLayout> label;
        if (line(rows_[r], 220 * s, ch, label)) dc->DrawTextLayout({left, std::round(top + float(r) * pitch + slide)}, label.Get(), color(cText));
    }
    float x = 0;
    int row = -1;
    for (size_t i = 0; i < cells_.size(); ++i) {
        auto& c = cells_[i];
        if (c.row != row) { row = c.row; x = left + 230 * s; }
        if (!c.layout) {
            if (!line(c.text, 220 * s, ch, c.layout)) return;
            DWRITE_TEXT_METRICS m{};
            c.layout->GetMetrics(&m);
            c.w = std::min(std::ceil(m.width), 220 * s) + (c.kind == Fixed ? 12 : 26) * s;
        }
        float y = std::round(top + float(c.row) * pitch + slide);
        c.rc = {x, y, x + c.w, y + ch};
        bool hot = hot_ == CellBtn + int(i) && c.kind != Fixed;
        if (c.on || hot || c.kind == Button) dc->FillRoundedRectangle({c.rc, 6 * s, 6 * s}, color(c.on || (hot && c.kind == Button) ? cSel : cTile));
        if (c.id == focusRow_ && c.value == focusValue_) dc->DrawRoundedRectangle({c.rc, 6 * s, 6 * s}, color(cText), 1.5f * s);
        dc->DrawTextLayout({x + (c.kind == Fixed ? 6 : 13) * s, y}, c.layout.Get(), color(c.on || hot || c.kind != Option ? cText : cDim));
        x += c.w + 6 * s;
    }

    std::wstring text = note_;
    if (text.empty()) {
        if (cfg_.change == Change::Start) text = tr(L"A new picture each time Wallblink starts.", L"Bei jedem Start von Wallblink kommt ein neues Bild.");
        if (cfg_.change == Change::Daily) text = tr(L"A new picture every day at midnight, or as soon as Wallblink runs. If you pick one yourself, it stays until then.",
                                                    L"Jeden Tag um Mitternacht ein neues Bild, oder sobald Wallblink läuft. Wählst du selbst eins, bleibt es bis dahin.");
        if (cfg_.change == Change::DayNight) text = tr(L"Switches at these times. If you pick a picture yourself, it stays until the next switch.",
                                                       L"Wechselt zu diesen Zeiten. Wählst du selbst ein Bild, bleibt es bis zum nächsten Wechsel.");
        if (!text.empty()) text += tr(L" Never while a game is in full screen.", L" Nie, während ein Spiel im Vollbild läuft.");
        if (!text.empty() && !autostart_)
            text += tr(L"\nThis only works while Wallblink is running, so it is best to turn on \x201CStart with Windows\x201D.",
                       L"\nDas klappt nur, solange Wallblink läuft. Am besten schaltest du \x201EMit Windows starten\x201C ein.");
    }
    if (!text.empty() && line(text, l.w - 2.0f * left, 48 * s, t)) {
        t->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        t->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        dc->DrawTextLayout({left, std::round(top + float(rows_.size()) * pitch + 6 * s)}, t.Get(), color(note_.empty() ? cDim : cWarn));
    }
}
